import AppKit
import os.log
import RemoteWindowsCore

/// Owns the main application window and the connection/pairing/catalog UI
/// (task RW-C-001, extended by RW-C-002, role C-CATALOG; the FR-09
/// launch control by RW-C-013, role C-APPS). Every control
/// performs a real action (plan rule 6): Connect/Disconnect drive the
/// `SignalingClient`, the pairing-code field feeds the pairing handshake
/// against the Windows Host, the status/host labels mirror the live
/// session state, and the catalog section (search field, table, Launch
/// button) lists the host's real app catalog with per-app launch state.
/// The Launch button is PAIRED-ONLY + CAPABILITY-GATED (task RW-C-013,
/// FR-09: the model's `launchControlsEnabled` gate — the Host must
/// advertise `launch` in its HELLO — mirrors the RW-C-011 RESIZE gate;
/// disabled = no packet, the model is the backstop). No decorative
/// controls.
final class AppController: NSObject, NSWindowDelegate,
    NSTableViewDataSource, NSTableViewDelegate, NSSearchFieldDelegate {
    private var window: NSWindow?
    private let preferences: Preferences
    private let client: SignalingClient
    /// The catalog + launch model (task RW-C-002; the FR-09 launch
    /// control gates added by RW-C-013 — moved to RemoteWindowsCore so
    /// the model is unit-testable; this controller is the thin AppKit
    /// layer over it).
    private var model: CatalogLaunchModel!
    /// The per-app close lifecycle (FR-12, PROTOCOL §11; the client
    /// half of the Host's merged close_app support, schema 0.2.0):
    /// the PAIRED-ONLY close control (one click, one `close_app`,
    /// fresh request_id, NO auto-retry) + the result state machine
    /// (ok → keep the row until the host's EXISTING `app_status`
    /// `closed` sweep; failure → surface the host's safe message +
    /// retryable). The model is unit-tested in RemoteWindowsCore; this
    /// controller is the thin AppKit layer (the catalog table's Close
    /// column — NOT RUN headless, the CLT has no display).
    private var closeModel: AppCloseModel!
    /// Client-local per-host catalog favorites (task HI-BOX-FAV-01):
    /// the AppKit-free model over the JSON preference file (owned by
    /// this controller — the thin AppKit layer is the same pattern as
    /// the launch/resize/frame-rate models).
    private var favoritesStore: FavoritesStore!

    private var stateLabel: NSTextField!
    private var hostNameLabel: NSTextField!
    private var hostAddressField: NSTextField!
    private var pairingCodeField: NSTextField!
    private var connectButton: NSButton!
    private var disconnectButton: NSButton!
    private var submitCodeButton: NSButton!

    // Catalog section (RW-C-002): replaces the old count-only label.
    private var catalogSection: NSStackView!
    private var catalogHeaderLabel: NSTextField!
    private var catalogCountLabel: NSTextField!
    private var catalogStatusLabel: NSTextField!
    private var searchField: NSSearchField!
    /// The "Favorites" filter checkbox (HI-BOX-FAV-01): restricts the
    /// table to favorited apps (combined with the search text).
    private var favoritesFilterButton: NSButton!
    /// The search + Favorites-filter row (hidden with the list).
    private var catalogFilterRow: NSStackView!
    private var catalogTable: NSTableView!
    private var catalogTableScroll: NSScrollView!
    private var catalogLaunchRow: NSStackView!
    private var launchButton: NSButton!

    // Media channel (RW-C-003, role C-PERF): the §9 media connection
    // (started on pairing), per-window stream state, and the decode/
    // render pipeline. Video windows are real NSWindows owned by the
    // pipeline (one per host window_id).
    private let pipeline = VideoPipeline()
    /// Dedicated background SERIAL decode-feed queues — ONE PER windowID
    /// (tasks FIX-DECODE-OFF-MAIN P0 + FIX-DECODE-THROUGHPUT-P1):
    /// `VTDecompressionSessionDecodeFrame` applies SYNCHRONOUS
    /// BACKPRESSURE — it blocked the feeding thread 7-24 s per frame
    /// under the slow AppleAVD HW decoder in this environment (~0.1-1.4
    /// fps). Pre-P0 the feed was dispatched onto the MAIN thread, so
    /// those blocks froze the main runloop (UI freeze + decode collapse
    /// + latency + the E2E harness "hang"). P0 moved the feed onto ONE
    /// shared background serial queue; P1 replaces it with a
    /// PER-WINDOWID registry: one shared queue is a head-of-line
    /// bottleneck — a slow stream's VT backpressure stalls EVERY other
    /// window's feed (DIAG: charmap longestStall 14846 ms -> 0 with
    /// per-stream queues). SERIAL per stream preserves frame ordering
    /// into that stream's VT session (the channel delivers frames in
    /// order; a concurrent queue would reorder them), and each window
    /// owns a distinct VTDecompressionSession/StreamSession — no shared
    /// VT state — so cross-window feeds proceed in PARALLEL. Queues are
    /// created on first feed and removed on teardown/session stop (the
    /// registry must not grow unboundedly). Presentation/render is NOT
    /// on these queues — the pipeline's output handler still hops
    /// noteDecode -> `VideoFrameSink.present` (CAMetalLayer) onto the
    /// main thread.
    private let decodeQueuesLock = NSLock()
    private var decodeQueues: [String: DispatchQueue] = [:]

    /// The stream's serial decode-feed queue (created on first feed).
    private func decodeQueue(for windowID: String) -> DispatchQueue {
        decodeQueuesLock.lock()
        defer { decodeQueuesLock.unlock() }
        if let queue = decodeQueues[windowID] { return queue }
        let queue = DispatchQueue(label: "remotewindows.video.decode.\(windowID)",
                                  qos: .userInitiated)
        decodeQueues[windowID] = queue
        return queue
    }

    /// Drop one stream's queue (window teardown). Idempotent.
    private func removeDecodeQueue(windowID: String) {
        decodeQueuesLock.lock()
        decodeQueues.removeValue(forKey: windowID)
        decodeQueuesLock.unlock()
    }

    /// Drop EVERY stream's queue (media-channel / session stop).
    private func removeAllDecodeQueues() {
        decodeQueuesLock.lock()
        decodeQueues.removeAll()
        decodeQueuesLock.unlock()
    }

    private var streamState: MediaStreamState?
    /// Media-channel AUTO-RECONNECT (task RW-C-015, the client half of
    /// the Host's merged RW-H-023): when the media channel (47988)
    /// drops mid-session — socket close, a §9.6 GCM-tag/framing
    /// failure, a handshake reject — the signaling session (47987) is
    /// unaffected and the client STAYS PAIRED; this model re-establishes
    /// the media channel on the client's own (a FRESH `MediaChannel` +
    /// FRESH `MediaStreamState` — per-window GCM packet_counters
    /// restart at 0, matching the Host's per-Conn reset — re-running
    /// the §9.2 handshake with the EXISTING session key: NO
    /// re-pairing), BOUNDED (5 retries, 1/2/4/8/8s backoff) with the
    /// HONEST `.mediaLost` terminal state — never an infinite loop,
    /// never two media connections at once (the Host's
    /// one-per-session supersession retires any stale duplicate). This
    /// controller is the thin AppKit layer (it builds the channels +
    /// streams frames to the pipeline). Code-reviewed AppKit (headless
    /// CLT, no display).
    private var mediaReconnect: MediaReconnectController!
    private var mediaStatusLabel: NSTextField!

    // Multi-window presentation (RW-C-007, role C-WINDOWS): the
    // per-window relationship graph (parent/owner, role, modality,
    // z-order, state, title, geometry — populated from
    // `window_announce` upserts and `window_update` partials) and the
    // per-window video surfaces it drives. `window_announce` is an
    // IDEMPOTENT UPSERT (the Host sends updates as re-sent announces):
    // create-if-new, update-in-place-if-known — never a duplicate.
    private let windowGraph = RemoteWindowRelationshipCoordinator()
    private var surfaces: [String: VideoSurfaceView] = [:]

    // Input routing + source-side dismissal (RW-C-008, role C-WINDOWS —
    // the client half of Stage 3A interactivity): the last applied
    // presentation plan (its `inputDecision` gates captured events:
    // blocked/non-visible windows emit no input) and the per-window
    // dismissal state machine (close → request_close / stop_streaming,
    // keep visible until the host confirms, failed close stays visible
    // + reported). The video NSWindows are this controller's delegates
    // (the native close button is intercepted — never a silent
    // local-only close).
    private var currentPlan: RemoteWindowPresentationPlan?
    private let dismissal = RemoteWindowDismissalCoordinator()
    /// Status line for dismissal results (pending / failed close);
    /// `nil` while it shows nothing.
    private var windowStatusLabel: NSTextField!
    private var statusWindowID: String?

    // Keyboard shortcut adaptation (RW-C-004, role C-INPUT): the
    // settings model (master/built-in/custom toggles + CRUD, persisted)
    // and the `ShortcutAdaptationService`. WIRED to the input
    // pipeline (task RW-C-009, FR-08 8.1): the capture view calls
    // `ShortcutAdaptationPipeline.inputEvents` at the
    // `InputEvent`-assembly point, gated by the per-window decision
    // supplier (paired + the plan's `inputDecision(for:) == .route` —
    // a remote window is the ACTIVE input target), so ⌘C → Ctrl+C
    // while the remote window is targeted and Mac shortcuts behave
    // normally locally otherwise. Also wired: input-state hygiene —
    // `service.reset()` on disconnect and on window focus loss
    // (FR-07/8.1: no key may remain logically pressed). Production
    // stores in `.standard` UserDefaults (the injected `preferences`
    // default; a non-standard test preferences would need a matching
    // store injected via the model initializer).
    private let shortcutsModel: KeyboardShortcutsSettingsModel
    private var shortcutsToggleButton: NSButton!
    private var shortcutsSection: NSStackView!

    // Power controls (RW-C-010, role C-POWER, FR-08 client): Sleep +
    // Shut Down, each with a confirmation dialog that NAMES the PC (the
    // paired host name) + warns about the effect. The model is the
    // state machine (confirmation before any packet; Cancel = NO
    // packet; Confirm = one system_power_request; result reported, NO
    // auto-retry; paired-only); this controller renders the dialog +
    // status line (code-reviewed AppKit, headless).
    private var powerModel: PowerControlModel!
    private var powerSection: NSStackView!
    private var sleepButton: NSButton!
    private var shutDownButton: NSButton!
    private var powerStatusLabel: NSTextField!

    // Synchronized resize + local scale + full-screen (task RW-C-011,
    // role C-WINDOWS/C-MEDIA, FR-04 client; host half RW-H-020): the
    // model is `RemoteWindowResizeController` (paired-only + RESIZE
    // capability gate; DEBOUNCE — noteLocalResize never sends, one
    // commit = one resize_request; the typed resize_ack's applied
    // post-clamp size is reported, no auto-retry); per-window full-
    // screen state machines (`WindowFullScreenState` — the toggle
    // decision; the NSWindow enter/exit is applied here); and the
    // "Remote Window Size" section (the "Resize Remote Window" +
    // "Full Screen" affordances). The video windows themselves are
    // user-resizable (the `VideoSurfaceView` style mask, RW-C-003) and
    // scale the decoded frame to the content size ASPECT-FIT LETTERBOX
    // (the pure `VideoContentScale` transform; stale-frame scaling on
    // every resize via `redrawLastFrame`). The Host's announced
    // geometry stays the window's RESTING size (the RW-C-007
    // re-announce / window_update path re-tracks the NSWindow).
    // P7 (Area 8): the per-window CROP presentation mode (centered
    // aspect-fill, CLIENT presentation only) is toggled by the crop
    // checkbox in the "Remote Window Size" section — the Host is
    // untouched (no packet is sent; the Host HWND geometry stays
    // constant while crop is on).
    private var resizeModel: RemoteWindowResizeController!
    private var fullScreenState: [String: WindowFullScreenState] = [:]
    private var videoSizeSection: NSStackView!
    private var resizeButton: NSButton!
    private var fullscreenButton: NSButton!
    /// P7 (Area 8): the per-window CROP toggle — a real NSButton
    /// checkbox (keyboard/AX reachable). CLIENT-PRESENTATION ONLY: it
    /// switches the target surface between the aspect-fit letterbox
    /// (default) and the centered aspect-fill crop; the Host is
    /// untouched (no packet is sent, the Host HWND geometry stays
    /// constant — the synchronized-resize button remains the only
    /// resize path). The surface owns the per-window state
    /// (`VideoSurfaceView.cropEnabled`); `refreshVideoSizeUI` syncs
    /// the checkbox to the target window.
    private var cropButton: NSButton!
    private var videoSizeStatusLabel: NSTextField!

    // Dynamic frame rate (task RW-C-012, role C-MEDIA, FR-06 client;
    // host half RW-H-021): the model is `FrameRateControlModel`
    // (per-window + global-default target FPS, the fire-and-forget
    // `frame_rate_request` sends, the SIMPLE + BOUNDED automatic
    // policy with hysteresis — see `FrameRateConstants` for the
    // documented heuristic; the per-window readout of the MEASURED
    // host rate + stream state/error + auto mode); this controller
    // renders the "Frame Rate" section (the per-window + global
    // default steppers, the auto-adjust toggle, the stats line),
    // feeds the model one metrics sample per window per second (the
    // 1 Hz tick from `pipeline.frameMetrics()` — the policy's
    // hysteresis unit), and routes `stream_status` to the readout.
    // The pipeline measures the client-side decode FPS + queue depth
    // + arrival→display latency (`FrameMetricsTracker`).
    // Code-reviewed AppKit (headless CLT, no display).
    private var frameRate: FrameRateControlModel!
    private var fpsSection: NSStackView!
    private var fpsGlobalStepper: NSStepper!
    private var fpsGlobalValueLabel: NSTextField!
    private var fpsWindowPopUp: NSPopUpButton!
    private var fpsWindowStepper: NSStepper!
    private var fpsWindowValueLabel: NSTextField!
    private var fpsAutoButton: NSButton!
    private var fpsStatusLabel: NSTextField!
    /// The popup's current window ids (rebuild only on change — the
    /// 1 Hz tick must not churn the popup).
    private var fpsPopupIDs: [String] = []
    /// The 1 Hz readout / automatic-policy tick (FR-06).
    private var fpsTimer: Timer?

    // MARK: P8b media delivery telemetry (os_log — the client's ONLY
    // log surface; no client file log — client_diag/README.md).
    // BOUNDED cadence (design note §9 item 4): one `media.delivery_stats`
    // line per ~2 s while a channel is open + the final
    // `media.channel_close` summary at close (never a per-frame log).
    // Counters + machine-readable IDs ONLY (content policy — never
    // keys/nonces/payloads/window titles). Epoch attribution:
    // `media.channel_open` / `media.channel_close` bracket each
    // connection epoch (anti-conflation rule 3: the client logs channel
    // open/close with the typed reason); the counters are per epoch
    // (a reconnect resets them — design note §9 item 5).
    private static let mediaLog = Logger(subsystem: "com.pc-coherence.remotewindows",
                                         category: "MediaDelivery")
    /// P8b alternate channel (acceptance 2026-12-18): the SAME bounded events are also persisted
    /// to a local file so they stay observable on machines where logd drops os_log info/notice.
    /// ADDITIVE — the os_log channel above is unchanged. (MediaTelemetryLog, Core/Media.)
    private static let mediaTelemetryLog = MediaTelemetryLog()
    private var mediaStatsTimer: Timer?
    private weak var mediaStatsChannel: MediaChannel?

    // Remembered hosts (task RW-C-014, role C-SEC — FR-10 / Stage-11
    // security, client half): the model is `RememberedHostsModel` over
    // the `KeychainStore` seam (production: `MacOSKeychainStore` — one
    // kSecClassGenericPassword item per host,
    // .whenUnlockedThisDeviceOnly: never synced to iCloud, never on
    // another device, never readable while locked; the headless unit
    // tests use the in-memory fake). This controller is the thin
    // AppKit layer: the list of remembered hosts + a per-host Connect /
    // Forget, and the "remember on successful pairing" hook. HONEST:
    // Connect pre-fills the stored identity and opens the connection;
    // the Host challenges and the pairing code field still prompts for
    // the FRESH 6-digit code (the v0.1.0 protocol has no host-issued
    // long-lived credential — docs/STATUS.md). Code-reviewed AppKit
    // (headless CLT, no display).
    private var rememberedHosts: RememberedHostsModel!
    private var rememberedHostsSection: NSStackView!
    private var rememberedHostsHintLabel: NSTextField!
    private var rememberedHostsRows: NSStackView!
    private var hostConnectButtons: [NSButton] = []
    private var hostForgetButtons: [NSButton] = []

    // Menu-bar (tray) presence (task HI-BOX-MENUBAR-TRAY, issue #13
    // "unable to open tray from a rwc"): an ADDITIVE NSStatusItem (the
    // app keeps its window + Dock icon — no LSUIElement) giving
    // tray-style access to the session: a disabled status line (the
    // session/connection state), "Show Window", "Disconnect" (the
    // EXISTING client-side teardown — no new wire message), and "Quit"
    // (the app has NO main menu, so the tray is its only Quit
    // affordance). The testable state → status/enablement mapping
    // lives in RemoteWindowsCore (`MenuBarStateModel` — the headless
    // test harness pins it; this controller is the thin AppKit layer,
    // the same pattern as the launch/power/resize models).
    // Code-reviewed AppKit (headless CLT, no display) — NOT RUN
    // headless.
    private var statusItem: NSStatusItem?
    /// The tray's disabled status-line header item (the session/
    /// connection state).
    private var menuBarStatusItem: NSMenuItem?
    private var menuBarShowWindowItem: NSMenuItem?
    private var menuBarDisconnectItem: NSMenuItem?
    private var menuBarQuitItem: NSMenuItem?

    private static let catalogNameColumnID = NSUserInterfaceItemIdentifier("catalog.name")
    private static let catalogCloseColumnID = NSUserInterfaceItemIdentifier("catalog.close")
    private static let catalogStatusColumnID = NSUserInterfaceItemIdentifier("catalog.status")
    private static let catalogFavoritesColumnID = NSUserInterfaceItemIdentifier("catalog.favorites")

    static let clientVersion = "0.1.0"

    init(preferences: Preferences = .shared,
         client: SignalingClient? = nil) {
        self.preferences = preferences
        let wiredClient = client ?? SignalingClient(
            transport: NWSignalingTransport(),
            config: .init(appVersion: AppController.clientVersion))
        self.client = wiredClient
        // FR-09 (task RW-C-013): the catalog + launch model (moved to
        // RemoteWindowsCore so the gates are unit-testable; the
        // capability gate reads the Host's HELLO through the client).
        self.model = CatalogLaunchModel(client: wiredClient)
        // FR-12 (close_app, PROTOCOL §11): the per-app close model —
        // the "is it open" check reads the launch model's phase (the
        // host is the source of truth); the paired-only gate + the
        // no-retry discipline live in the model + the client's
        // paired-only `closeApp` send (the backstop — unpaired,
        // nothing is ever sent).
        self.closeModel = AppCloseModel(client: wiredClient, launchModel: self.model)
        // HI-BOX-FAV-01: the client-local favorites (JSON preference
        // file — read on launch, so the per-host lists survive app
        // restarts and re-pairings with the same host).
        self.favoritesStore = FavoritesStore()
        self.powerModel = PowerControlModel(client: wiredClient)
        self.resizeModel = RemoteWindowResizeController(client: wiredClient)
        // FR-06 (task RW-C-012): the frame-rate control model (the
        // model owns the paired-only gate; the UI enables/disables
        // with it — unpaired, NO frame_rate_request is ever sent).
        self.frameRate = FrameRateControlModel(client: wiredClient)
        // FR-10 / Stage-11 (task RW-C-014, role C-SEC): remembered
        // hosts over the REAL Keychain store (the secure seam — one
        // .whenUnlockedThisDeviceOnly item per host; the headless
        // tests use the in-memory fake). The model reads on launch
        // (init) so the section is populated at startup.
        self.rememberedHosts = RememberedHostsModel(
            store: MacOSKeychainStore(), client: wiredClient)
        self.shortcutsModel = KeyboardShortcutsSettingsModel(
            preferences: preferences, store: CustomShortcutStore())
        super.init()
        // Media auto-reconnect (task RW-C-015): the model owns the
        // bounded retry state machine (main-thread-only, like the rest
        // of the session wiring); this controller builds the channels
        // and streams the frames to the pipeline. The production
        // scheduler uses one-shot timers on the main queue.
        self.mediaReconnect = MediaReconnectController(
            isPaired: { [weak self] in
                self?.client.state == .paired
            },
            makeChannel: { [weak self] in
                self?.buildMediaChannel()
            },
            scheduler: MainQueueReconnectScheduler())
        // Transport callbacks may arrive off the main queue — hop.
        wiredClient.onStateChanged = { [weak self] state in
            DispatchQueue.main.async {
                self?.rememberHostOnPairing(state)
                self?.refreshUI()
            }
        }
        wiredClient.onCatalog = { [weak self] catalog in
            DispatchQueue.main.async {
                self?.model.applyCatalog(catalog)
                self?.refreshCatalogUI()
            }
        }
        wiredClient.onLaunchResult = { [weak self] result in
            DispatchQueue.main.async {
                self?.model.applyLaunchResult(result)
                self?.refreshCatalogUI()
            }
        }
        wiredClient.onCloseAppResult = { [weak self] result in
            DispatchQueue.main.async {
                self?.handleCloseAppResult(result)
            }
        }
        wiredClient.onAppStatus = { [weak self] status in
            DispatchQueue.main.async {
                self?.handleAppStatus(status)
            }
        }
        wiredClient.onWindowAnnounce = { [weak self] announce in
            DispatchQueue.main.async {
                self?.handleWindowAnnounce(announce)
            }
        }
        wiredClient.onWindowRemove = { [weak self] remove in
            DispatchQueue.main.async {
                self?.handleWindowRemove(remove)
            }
        }
        wiredClient.onWindowUpdate = { [weak self] update in
            DispatchQueue.main.async {
                self?.handleWindowUpdate(update)
            }
        }
        wiredClient.onWindowActionResult = { [weak self] result in
            DispatchQueue.main.async {
                self?.handleWindowActionResult(result)
            }
        }
        wiredClient.onSystemPowerResult = { [weak self] result in
            DispatchQueue.main.async {
                self?.handleSystemPowerResult(result)
            }
        }
        wiredClient.onResizeAck = { [weak self] ack in
            DispatchQueue.main.async {
                self?.handleResizeAck(ack)
            }
        }
        // FR-06 (task RW-C-012): the host's stream_status (the
        // MEASURED actual fps + state + error) routes to the frame-
        // rate readout — paired-only (the same pattern as the other
        // result types; previously dropped by the default branch).
        wiredClient.onStreamStatus = { [weak self] status in
            DispatchQueue.main.async {
                self?.frameRate.applyStreamStatus(status)
                self?.refreshFpsUI()
            }
        }
    }

    deinit {
        // Remove the tray item before its menu items' targets go away
        // (defensive — in production the controller lives for the app's
        // lifetime).
        statusItem = nil
        client.disconnect()
    }

    func showMainWindow() {
        let win = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 560, height: 560),
            styleMask: [.titled, .closable, .miniaturizable, .resizable],
            backing: .buffered,
            defer: false
        )
        win.title = L10n.t("app.title")
        win.isReleasedWhenClosed = false
        win.delegate = self
        // HI-BOX-CLIENT-FIXES (user E2E defect 2): the window is
        // resizable again. The content column has a natural minimum
        // width (the 520pt catalog table + the 20pt margins) — keep
        // the window from resizing below it into a broken layout.
        win.contentMinSize = NSSize(width: 560, height: 240)

        let stack = NSStackView()
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 14
        stack.translatesAutoresizingMaskIntoConstraints = false

        let title = makeLabel(L10n.t("app.title"), bold: true)
        let version = makeLabel(
            L10n.t("app.versionLabel") + " " + AppController.clientVersion)

        // Host address + connect controls row.
        hostAddressField = NSTextField(
            string: "\(preferences.hostAddress):\(preferences.hostPort)")
        hostAddressField.translatesAutoresizingMaskIntoConstraints = false
        hostAddressField.placeholderString = L10n.t("host.placeholder")
        hostAddressField.widthAnchor.constraint(equalToConstant: 260).isActive = true
        connectButton = makeButton(L10n.t("connect.button"),
                                   action: #selector(connectAction))
        disconnectButton = makeButton(L10n.t("disconnect.button"),
                                      action: #selector(disconnectAction))
        let hostRow = NSStackView(views: [
            makeLabel(L10n.t("pref.host_address_label")),
            hostAddressField,
            connectButton,
            disconnectButton,
        ])
        hostRow.orientation = .horizontal
        hostRow.spacing = 8

        // Pairing code row.
        pairingCodeField = NSTextField(string: "")
        pairingCodeField.translatesAutoresizingMaskIntoConstraints = false
        pairingCodeField.placeholderString = L10n.t("pairingCode.placeholder")
        pairingCodeField.widthAnchor.constraint(equalToConstant: 120).isActive = true
        submitCodeButton = makeButton(L10n.t("pairingCode.submit"),
                                      action: #selector(submitCodeAction))
        let codeRow = NSStackView(views: [
            makeLabel(L10n.t("pairingCode.label")),
            pairingCodeField,
            submitCodeButton,
        ])
        codeRow.orientation = .horizontal
        codeRow.spacing = 8

        stateLabel = makeLabel("")
        hostNameLabel = makeLabel("")
        hostNameLabel.textColor = .secondaryLabelColor
        mediaStatusLabel = makeLabel("")
        mediaStatusLabel.textColor = .secondaryLabelColor
        // Dismissal status (task RW-C-008): pending / failed close of a
        // remote window. Empty while nothing is in flight.
        windowStatusLabel = makeLabel("")
        windowStatusLabel.textColor = .secondaryLabelColor

        let catalogSection = makeCatalogSection()

        // Power section (task RW-C-010): Sleep + Shut Down, each
        // confirming (naming the PC + the effect) before any packet.
        // Code-reviewed AppKit (headless CLT, no display).
        let powerSection = makePowerSection()

        // Remote Window Size section (task RW-C-011, FR-04 client):
        // "Resize Remote Window" (the debounced synchronized
        // resize_request) + "Full Screen" (per-video-window toggle) +
        // the applied-size / status line. Hidden until paired AND a
        // remote window is presented. Code-reviewed AppKit (headless
        // CLT, no display).
        let videoSizeSection = makeVideoSizeSection()

        // Frame Rate section (task RW-C-012, FR-06 client): the
        // per-window + global-default target steppers (bounds
        // [0..240] enforced client-side in the model), the auto-
        // adjust toggle, and the 1 Hz stats line (target + the
        // MEASURED host rate + decode rate + queue + latency +
        // auto mode). Hidden while unpaired. Code-reviewed AppKit
        // (headless CLT, no display).
        let fpsSection = makeFrameRateSection()

        // Remembered hosts section (task RW-C-014, role C-SEC): the
        // list of remembered hosts + per-host Connect / Forget
        // (hidden while the Keychain store is empty — no fake rows).
        let rememberedHostsSection = makeRememberedHostsSection()

        // Keyboard Shortcuts section (RW-C-004): the initial disclosure
        // state comes from the unit-testable Core contract
        // `KeyboardShortcutsSectionDisclosure` (HI-BOX-KEYBOARD-SHORTCUTS,
        // issue #12 — the add-shortcut UI was undiscoverable while
        // hidden by default behind this toggle; plan §6.1: Settings →
        // Keyboard Shortcuts). The toggle button still collapses/expands
        // the section at runtime.
        shortcutsToggleButton = makeButton(
            L10n.t("shortcuts.section.title"),
            action: #selector(toggleShortcutsSection))
        shortcutsSection = NSStackView(
            views: [KeyboardShortcutsSettingsView(model: shortcutsModel)])
        shortcutsSection.orientation = .vertical
        shortcutsSection.alignment = .leading
        shortcutsSection.spacing = 8
        shortcutsSection.isHidden =
            KeyboardShortcutsSectionDisclosure.initial.isSectionHidden

        [title, version, hostRow, codeRow, stateLabel, hostNameLabel,
         mediaStatusLabel, windowStatusLabel, rememberedHostsSection,
         powerSection, videoSizeSection,
         fpsSection,
         shortcutsToggleButton,
         shortcutsSection, catalogSection]
            .forEach { stack.addArrangedSubview($0) }

        // Wrap the main content column in an NSScrollView (task
        // HI-BOX-UI-FIX, defect A): the full paired-state column exceeds
        // the default 560pt content height (the headless UI trace measured
        // ~919pt with 1 remembered host + an 84-entry catalog), so the
        // scroller stays — the window is now resizable (HI-BOX-CLIENT-
        // FIXES, user E2E defect 2, superseding the "deliberately NOT
        // resizable" decision of HI-BOX-UI-FIX), and the wide single-
        // line hint labels no longer drag the width (they wrap within
        // the 520pt content column), so the default 560pt width holds.
        // The scroll view becomes
        // the window content; the stack stays its document view with the
        // same 20pt margins. Hidden arranged subviews (Remote Window
        // Size, Shortcuts) still collapse the stack's intrinsic height
        // unchanged, so their refresh paths keep working.
        let content = win.contentView!
        let scroll = NSScrollView()
        scroll.translatesAutoresizingMaskIntoConstraints = false
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.drawsBackground = false
        scroll.documentView = stack
        content.addSubview(scroll)
        NSLayoutConstraint.activate([
            scroll.leadingAnchor.constraint(equalTo: content.leadingAnchor),
            scroll.trailingAnchor.constraint(equalTo: content.trailingAnchor),
            scroll.topAnchor.constraint(equalTo: content.topAnchor),
            scroll.bottomAnchor.constraint(equalTo: content.bottomAnchor),
            stack.leadingAnchor.constraint(equalTo: scroll.contentView.leadingAnchor, constant: 20),
            stack.trailingAnchor.constraint(equalTo: scroll.contentView.trailingAnchor, constant: -20),
            stack.topAnchor.constraint(equalTo: scroll.contentView.topAnchor, constant: 20),
        ])

        win.center()
        win.makeKeyAndOrderFront(nil)
        window = win
        refreshUI()  // also refreshes the Remembered Hosts section
        startFpsTimer()
        // Menu-bar (tray) presence (task HI-BOX-MENUBAR-TRAY, issue
        // #13): installed AFTER the UI is built so the first
        // `refreshMenuBar()` mirrors live state. Idempotent (the tray
        // outlives window re-creations).
        installMenuBar()
    }

    /// The 1 Hz FR-06 tick: feed the automatic policy one metrics
    /// sample per presented window (from the decode pipeline's
    /// measured metrics) + refresh the stats line. Runs for the life
    /// of the main window (cheap: snapshot + dict copies).
    private func startFpsTimer() {
        guard fpsTimer == nil else { return }
        let timer = Timer(timeInterval: 1.0, repeats: true) { [weak self] _ in
            self?.fpsTick()
        }
        // .common: keeps ticking during live resize / tracking.
        RunLoop.main.add(timer, forMode: .common)
        fpsTimer = timer
    }

    // MARK: Menu-bar (tray) presence (task HI-BOX-MENUBAR-TRAY, issue #13)

    /// Build the tray (issue #13 "unable to open tray from a rwc" — the
    /// client had NO menu-bar presence at all): an ADDITIVE
    /// `NSStatusItem` (the app keeps its window + Dock icon — no
    /// LSUIElement) whose menu gives tray-style access to the session:
    /// - a DISABLED status line: the session/connection state from
    ///   `MenuBarStateModel` (RemoteWindowsCore — the headless tests
    ///   pin the mapping; AppKit is code-reviewed only);
    /// - "Show Window": activate the app + raise the main window (or
    ///   re-create it if it was closed);
    /// - "Disconnect": the EXISTING client-side teardown
    ///   (`disconnectAction` → `SignalingClient.disconnect`) — NO new
    ///   wire message;
    /// - "Quit": `NSApp.terminate` — the app has NO main menu, so this
    ///   is the only Quit affordance.
    /// Idempotent (the tray outlives window re-creations).
    private func installMenuBar() {
        guard statusItem == nil else { return }
        let item = NSStatusBar.system.statusItem(
            withLength: NSStatusItem.variableLength)
        if let button = item.button {
            // System template image (the same SF Symbol idiom as the
            // favorites star; the deployment target is macOS 13).
            let image = NSImage(systemSymbolName: "desktopcomputer",
                                accessibilityDescription: L10n.t("app.title"))
            image?.isTemplate = true
            button.image = image
        }
        let menu = NSMenu()
        // The disabled status-line header (the session/connection state).
        let status = NSMenuItem(title: "", action: nil, keyEquivalent: "")
        status.isEnabled = false
        menu.addItem(status)
        menu.addItem(.separator())
        let showWindow = NSMenuItem(title: L10n.t("menubar.showWindow"),
                                    action: #selector(menuBarShowWindowAction),
                                    keyEquivalent: "")
        showWindow.target = self
        menu.addItem(showWindow)
        // The EXISTING disconnect path — the same action as the main
        // window's Disconnect button (no new wire message).
        let disconnect = NSMenuItem(title: L10n.t("disconnect.button"),
                                    action: #selector(disconnectAction),
                                    keyEquivalent: "")
        disconnect.target = self
        menu.addItem(disconnect)
        menu.addItem(.separator())
        // Quit — the app has NO main menu, so the tray is its only Quit
        // affordance (target nil → the responder chain reaches NSApp).
        let quit = NSMenuItem(
            title: String(format: L10n.t("menubar.quitFormat"),
                          L10n.t("app.title")),
            action: #selector(NSApplication.terminate(_:)),
            keyEquivalent: "q")
        menu.addItem(quit)
        item.menu = menu
        statusItem = item
        menuBarStatusItem = status
        menuBarShowWindowItem = showWindow
        menuBarDisconnectItem = disconnect
        menuBarQuitItem = quit
        refreshMenuBar()
    }

    /// Refresh the tray's status line + item enablement from the Core
    /// model (the model is the backstop; this is the thin AppKit
    /// mirror). Hooked into the EXISTING state-change points —
    /// `refreshUI` (the `SignalingClient.onStateChanged` hop) and
    /// `refreshMediaLabel` (the media-channel open/close) — NO polling.
    private func refreshMenuBar() {
        guard statusItem != nil else { return }
        let snapshot = MenuBarStateModel.snapshot(
            signaling: client.state,
            mediaStreaming: isMediaStreaming)
        menuBarStatusItem?.title = snapshot.statusText
        menuBarDisconnectItem?.isEnabled = snapshot.disconnectEnabled
        menuBarShowWindowItem?.isEnabled = snapshot.showWindowEnabled
        menuBarQuitItem?.isEnabled = snapshot.quitEnabled
    }

    /// The §9 media refinement for the tray status line: "Streaming"
    /// iff paired with an OPEN media channel (the same source
    /// `refreshMediaLabel` reads).
    private var isMediaStreaming: Bool {
        guard client.state == .paired,
              let channel = mediaReconnect.currentChannel else { return false }
        return channel.state == .open
    }

    /// "Show Window" (tray): activate the app and raise the main
    /// window — the existing window-raise idiom
    /// (`makeKeyAndOrderFront`, what `showMainWindow` uses); if the
    /// window was closed (video windows can keep the app alive),
    /// re-create it via the existing `showMainWindow` path.
    @objc private func menuBarShowWindowAction() {
        NSApp.activate(ignoringOtherApps: true)
        if let window, window.isVisible {
            window.makeKeyAndOrderFront(nil)
        } else {
            showMainWindow()
        }
    }

    // MARK: Catalog section (RW-C-002)

    /// Search field + sorted table + Launch button. The section is
    /// hidden while not paired; an empty catalog keeps the honest empty
    /// message instead of a table (no fake rows).
    private func makeCatalogSection() -> NSStackView {
        catalogHeaderLabel = makeLabel(L10n.t("catalog.title"), bold: true)
        catalogCountLabel = makeLabel("")
        catalogCountLabel.textColor = .secondaryLabelColor
        let catalogHeaderRow = NSStackView(views: [catalogHeaderLabel, catalogCountLabel])
        catalogHeaderRow.orientation = .horizontal
        catalogHeaderRow.spacing = 8

        // Live search: filters by case-insensitive substring on
        // display_name as the user types.
        searchField = NSSearchField()
        searchField.translatesAutoresizingMaskIntoConstraints = false
        searchField.placeholderString = L10n.t("catalog.search.placeholder")
        searchField.delegate = self
        searchField.widthAnchor.constraint(equalToConstant: 470).isActive = true

        // HI-BOX-FAV-01: the "Favorites" filter (same checkbox style as
        // the Frame Rate section's Auto-adjust toggle): checked ⇒ the
        // table shows only favorited apps, combined with the search
        // text (favorites ∩ search match). Client-local — toggling
        // sends nothing to the Host.
        favoritesFilterButton = NSButton(
            checkboxWithTitle: L10n.t("catalog.favorites"),
            target: self,
            action: #selector(favoritesFilterToggled))
        favoritesFilterButton.state = .off
        let catalogFilterRow = NSStackView(views: [searchField,
                                                   favoritesFilterButton])
        catalogFilterRow.orientation = .horizontal
        catalogFilterRow.alignment = .centerY
        catalogFilterRow.spacing = 8
        self.catalogFilterRow = catalogFilterRow

        catalogTable = NSTableView()
        let nameColumn = NSTableColumn(identifier: Self.catalogNameColumnID)
        nameColumn.title = L10n.t("catalog.column.name")
        nameColumn.width = 300
        nameColumn.minWidth = 120
        // FR-12 (close_app, PROTOCOL §11): the per-row Close button —
        // the 2nd column, right after Name (the user's request: "a
        // table of already-opened apps with a Close button in a 2nd
        // column"). Enabled IFF the app is open (started/running per
        // the launch model) AND the session is paired AND no close is
        // in flight (the model is the backstop — unpaired / not open /
        // pending, nothing is ever sent). NOT RUN headless (the CLT
        // has no display).
        let closeColumn = NSTableColumn(identifier: Self.catalogCloseColumnID)
        closeColumn.title = L10n.t("catalog.column.close")
        closeColumn.width = 70
        closeColumn.minWidth = 60
        closeColumn.maxWidth = 100
        let statusColumn = NSTableColumn(identifier: Self.catalogStatusColumnID)
        statusColumn.title = L10n.t("catalog.column.status")
        statusColumn.width = 170
        statusColumn.minWidth = 100
        // HI-BOX-FAV-01: the per-row star toggle (a narrow icon column
        // — the row's star reflects favorited/not for the CURRENT
        // host). No header text (the column is icon-only).
        let favoritesColumn = NSTableColumn(identifier: Self.catalogFavoritesColumnID)
        favoritesColumn.title = ""
        favoritesColumn.width = 32
        favoritesColumn.minWidth = 32
        favoritesColumn.maxWidth = 40
        catalogTable.addTableColumn(nameColumn)
        catalogTable.addTableColumn(closeColumn)
        catalogTable.addTableColumn(statusColumn)
        catalogTable.addTableColumn(favoritesColumn)
        catalogTable.usesAlternatingRowBackgroundColors = true
        catalogTable.allowsMultipleSelection = false
        catalogTable.dataSource = self
        catalogTable.delegate = self
        catalogTableScroll = NSScrollView()
        catalogTableScroll.documentView = catalogTable
        catalogTableScroll.hasVerticalScroller = true
        catalogTableScroll.autohidesScrollers = true
        catalogTableScroll.translatesAutoresizingMaskIntoConstraints = false
        catalogTableScroll.widthAnchor.constraint(equalToConstant: 520).isActive = true
        catalogTableScroll.heightAnchor.constraint(equalToConstant: 200).isActive = true

        launchButton = makeButton(L10n.t("catalog.launch"),
                                  action: #selector(launchAction))
        catalogStatusLabel = makeLabel("")
        catalogStatusLabel.textColor = .secondaryLabelColor
        catalogLaunchRow = NSStackView(views: [launchButton, catalogStatusLabel])
        catalogLaunchRow.orientation = .horizontal
        catalogLaunchRow.spacing = 8

        let section = NSStackView(views: [catalogHeaderRow, catalogFilterRow,
                                          catalogTableScroll, catalogLaunchRow])
        section.orientation = .vertical
        section.alignment = .leading
        section.spacing = 8
        section.isHidden = true
        catalogSection = section
        return section
    }

    // MARK: Power section (task RW-C-010, FR-08 client)

    /// "Power" header + Sleep / Shut Down buttons + result status line.
    /// The controls are enabled only while PAIRED (PROTOCOL §6: power
    /// requests are paired-only; the model's `controlsEnabled` gate is
    /// the backstop — unpaired, nothing is ever sent).
    private func makePowerSection() -> NSStackView {
        let headerLabel = makeLabel(L10n.t("power.title"), bold: true)
        sleepButton = makeButton(L10n.t("power.sleep.button"),
                                 action: #selector(sleepAction))
        shutDownButton = makeButton(L10n.t("power.shutdown.button"),
                                    action: #selector(shutDownAction))
        let buttonsRow = NSStackView(views: [sleepButton, shutDownButton])
        buttonsRow.orientation = .horizontal
        buttonsRow.spacing = 8
        powerStatusLabel = makeLabel("")
        powerStatusLabel.textColor = .secondaryLabelColor
        let section = NSStackView(views: [headerLabel, buttonsRow,
                                          powerStatusLabel])
        section.orientation = .vertical
        section.alignment = .leading
        section.spacing = 4
        section.isHidden = true
        powerSection = section
        return section
    }

    // MARK: Remote Window Size section (task RW-C-011, FR-04 client)

    /// "Remote Window Size" header + hint + the three affordances
    /// ("Resize Remote Window" + "Full Screen" + "Crop to Fill") +
    /// the status line (the applied post-clamp size / resize state /
    /// full-screen / crop availability). HIDDEN while unpaired or
    /// while no remote window is presented (`refreshVideoSizeUI`);
    /// the resize button is additionally gated on the Host's RESIZE
    /// capability (RW-H-020 — without it, NO packet is ever sent, the
    /// model is the backstop). The crop toggle (P7, Area 8) is
    /// CLIENT-PRESENTATION ONLY — it sends NO packet (the Host is
    /// untouched). Code-reviewed AppKit (headless CLT, no display).
    private func makeVideoSizeSection() -> NSStackView {
        let headerLabel = makeLabel(L10n.t("video.resize.title"), bold: true)
        let hintLabel = makeLabel(L10n.t("video.resize.hint"))
        hintLabel.textColor = .secondaryLabelColor
        // HI-BOX-CLIENT-FIXES (user E2E defect 2): wrap the hint within
        // the 520pt content column (measured ~932pt single-line at the
        // system font — the 480pt bound is the file's established
        // hint idiom, cf. the remembered-hosts hint) so its intrinsic
        // size no longer drags the window wide.
        hintLabel.lineBreakMode = .byWordWrapping
        hintLabel.maximumNumberOfLines = 0
        hintLabel.preferredMaxLayoutWidth = 480
        resizeButton = makeButton(L10n.t("video.resize.button"),
                                  action: #selector(resizeRemoteWindowAction))
        fullscreenButton = makeButton(L10n.t("video.fullscreen.button"),
                                      action: #selector(fullscreenAction))
        // P7 (Area 8): the per-window CROP toggle — a real NSButton
        // checkbox (keyboard/AX reachable), client presentation only:
        // it switches the target surface between the aspect-fit
        // letterbox (default) and the centered aspect-fill crop (the
        // Host is untouched; no packet is sent).
        cropButton = NSButton(checkboxWithTitle: L10n.t("video.crop.button"),
                              target: self,
                              action: #selector(cropToggleAction))
        let buttonsRow = NSStackView(views: [resizeButton, fullscreenButton,
                                             cropButton])
        buttonsRow.orientation = .horizontal
        buttonsRow.spacing = 8
        videoSizeStatusLabel = makeLabel("")
        videoSizeStatusLabel.textColor = .secondaryLabelColor
        let section = NSStackView(views: [headerLabel, hintLabel, buttonsRow,
                                          videoSizeStatusLabel])
        section.orientation = .vertical
        section.alignment = .leading
        section.spacing = 4
        section.isHidden = true
        videoSizeSection = section
        return section
    }

    // MARK: Frame Rate section (task RW-C-012, FR-06 client)

    /// "Frame Rate" header + hint + the GLOBAL DEFAULT stepper row +
    /// the PER-WINDOW row (window popup + stepper) + the auto-adjust
    /// toggle + the 1 Hz stats line (the MEASURED host rate, the
    /// decode rate, the queue depth, the latency, the auto mode).
    /// Hidden while unpaired (PROTOCOL §6: frame_rate_request is
    /// paired-only; the model's `controlsEnabled` gate is the
    /// backstop — unpaired, nothing is ever sent). The steppers span
    /// 0...240 (paused...the protocol ceiling); the model clamps
    /// anyway. Code-reviewed AppKit (headless CLT, no display).
    private func makeFrameRateSection() -> NSStackView {
        let headerLabel = makeLabel(L10n.t("video.fps.title"), bold: true)
        let hintLabel = makeLabel(L10n.t("video.fps.hint"))
        hintLabel.textColor = .secondaryLabelColor
        // HI-BOX-CLIENT-FIXES (user E2E defect 2): the ~284-char hint
        // is the single widest label in the column (measured ~1679pt
        // single-line at the system font — 3.2× the 520pt content
        // column) and was dragging the window wide: wrap it within the
        // column (the file's established hint idiom, cf. the
        // remembered-hosts hint — 480pt bound) so its intrinsic size
        // no longer drags the window.
        hintLabel.lineBreakMode = .byWordWrapping
        hintLabel.maximumNumberOfLines = 0
        hintLabel.preferredMaxLayoutWidth = 480

        // Global default row (applies to every presented window + to
        // windows presented afterwards — the model fans out).
        fpsGlobalStepper = NSStepper()
        fpsGlobalStepper.minValue = 0
        fpsGlobalStepper.maxValue = Double(FrameRateConstants.maxFps)
        fpsGlobalStepper.increment = 1
        fpsGlobalStepper.valueWraps = false
        fpsGlobalStepper.integerValue = Int(FrameRateConstants.defaultGlobalTarget)
        fpsGlobalStepper.target = self
        fpsGlobalStepper.action = #selector(fpsGlobalStepperChanged)
        fpsGlobalValueLabel = makeLabel("")
        let globalRow = NSStackView(views: [
            makeLabel(L10n.t("video.fps.global")),
            fpsGlobalStepper,
            fpsGlobalValueLabel,
        ])
        globalRow.orientation = .horizontal
        globalRow.spacing = 8

        // Per-window row: pick the window + its own target stepper.
        fpsWindowPopUp = NSPopUpButton()
        fpsWindowPopUp.target = self
        fpsWindowPopUp.action = #selector(fpsWindowPopUpChanged)
        fpsWindowStepper = NSStepper()
        fpsWindowStepper.minValue = 0
        fpsWindowStepper.maxValue = Double(FrameRateConstants.maxFps)
        fpsWindowStepper.increment = 1
        fpsWindowStepper.valueWraps = false
        fpsWindowStepper.integerValue = Int(FrameRateConstants.defaultGlobalTarget)
        fpsWindowStepper.target = self
        fpsWindowStepper.action = #selector(fpsWindowStepperChanged)
        fpsWindowValueLabel = makeLabel("")
        let windowRow = NSStackView(views: [
            makeLabel(L10n.t("video.fps.window")),
            fpsWindowPopUp,
            fpsWindowStepper,
            fpsWindowValueLabel,
        ])
        windowRow.orientation = .horizontal
        windowRow.spacing = 8

        // The auto-adjust toggle (per the SELECTED window — enabling
        // also clears a manual override; disabling = manual mode).
        fpsAutoButton = NSButton(checkboxWithTitle: L10n.t("video.fps.auto"),
                                 target: self,
                                 action: #selector(fpsAutoToggled))
        fpsAutoButton.state = .on

        fpsStatusLabel = makeLabel("")
        fpsStatusLabel.textColor = .secondaryLabelColor

        let section = NSStackView(views: [headerLabel, hintLabel, globalRow,
                                          windowRow, fpsAutoButton,
                                          fpsStatusLabel])
        section.orientation = .vertical
        section.alignment = .leading
        section.spacing = 4
        section.isHidden = true
        fpsSection = section
        return section
    }

    // MARK: Frame Rate actions (task RW-C-012)

    /// The GLOBAL DEFAULT stepper: one clamped model set (which fans
    /// out one fire-and-forget request per presented window, non-user
    /// — the auto-adjust is NOT paused). Disabled unpaired.
    @objc private func fpsGlobalStepperChanged() {
        guard frameRate.controlsEnabled else { return }
        let applied = frameRate.setGlobalDefault(fpsGlobalStepper.integerValue)
        if let applied {
            fpsGlobalStepper.integerValue = Int(applied)
            fpsGlobalValueLabel.stringValue = fpsValueText(applied)
            refreshFpsUI()
        }
    }

    /// The PER-WINDOW stepper: one EXPLICIT user set (pauses the
    /// auto-adjust for that window — the manual override). Disabled
    /// unpaired or with no window selected.
    @objc private func fpsWindowStepperChanged() {
        guard frameRate.controlsEnabled,
              let windowID = fpsSelectedWindowID() else { return }
        let applied = frameRate.setTarget(windowID: windowID,
                                          fps: fpsWindowStepper.integerValue,
                                          byUser: true)
        if let applied {
            fpsWindowStepper.integerValue = Int(applied)
            fpsWindowValueLabel.stringValue = fpsValueText(applied)
            refreshFpsUI()
        }
    }

    /// The window popup: re-point the per-window row at the picked
    /// window (its target / auto state / stats line).
    @objc private func fpsWindowPopUpChanged() {
        refreshFpsUI()
    }

    /// The auto-adjust toggle (per the selected window).
    @objc private func fpsAutoToggled() {
        guard let windowID = fpsSelectedWindowID() else { return }
        frameRate.setAutoEnabled(windowID: windowID,
                                 enabled: fpsAutoButton.state == .on)
        refreshFpsUI()
    }

    /// The fps value label text (0 = the localized "paused").
    private func fpsValueText(_ fps: UInt32) -> String {
        fps == 0 ? L10n.t("video.fps.paused")
                 : String(format: L10n.t("video.fps.fpsInt"), fps)
    }

    /// The window the per-window row points at: the popup's current
    /// selection (kept across ticks); falls back to the first
    /// presented window (deterministic — the model's presentation
    /// order).
    private func fpsSelectedWindowID() -> String? {
        let presented = frameRate.presentedWindows
        guard !presented.isEmpty else { return nil }
        if let selected = fpsWindowPopUp.selectedItem?.representedObject as? String,
           presented.contains(selected) {
            return selected
        }
        return presented.first
    }

    /// The 1 Hz tick (FR-06): feed the automatic policy one metrics
    /// sample per presented window (per-window independence — each
    /// window's policy consumes only ITS metrics; windows without a
    /// decode session yet get no sample) + refresh the section.
    private func fpsTick() {
        guard client.state == .paired else {
            refreshFpsUI()
            return
        }
        let metrics = pipeline.frameMetrics()
        var byWindow: [String: VideoPipeline.FrameMetricsSnapshot] = [:]
        for m in metrics { byWindow[m.windowID] = m }
        for windowID in frameRate.presentedWindows {
            guard let m = byWindow[windowID] else { continue }
            _ = frameRate.applyMetrics(
                windowID: windowID,
                sample: FrameRateMetricsSample(decodeFps: m.decodedFps,
                                               queueDepth: m.queueDepth,
                                               latencyMs: m.lastArrivalToDisplayMs))
        }
        refreshFpsUI()
    }

    /// Refresh the "Frame Rate" section (task RW-C-012): visible iff
    /// PAIRED; the popup is rebuilt only when the presented-window
    /// set changes; the steppers/labels/checkbox follow the model
    /// (the model is authoritative — the tick may have moved the
    /// target via the automatic policy).
    private func refreshFpsUI() {
        let paired = client.state == .paired
        fpsSection.isHidden = !paired
        guard paired else { return }

        // Global default row (the model's current value is
        // authoritative — a policy send never changes the default).
        fpsGlobalStepper.integerValue = Int(frameRate.globalDefaultFps)
        fpsGlobalValueLabel.stringValue =
            fpsValueText(frameRate.globalDefaultFps)

        // Per-window row: rebuild the popup only on a membership
        // change (the 1 Hz tick must not churn the selection).
        let presented = frameRate.presentedWindows
        if presented != fpsPopupIDs {
            fpsPopupIDs = presented
            let previous = fpsSelectedWindowID()
            fpsWindowPopUp.removeAllItems()
            for windowID in presented {
                let title = fpsWindowTitle(windowID)
                fpsWindowPopUp.addItem(withTitle: title)
                fpsWindowPopUp.lastItem?.representedObject = windowID
            }
            if let previous, let idx = presented.firstIndex(of: previous) {
                fpsWindowPopUp.selectItem(at: idx)
            } else {
                fpsWindowPopUp.selectItem(at: 0)
            }
        }

        if let windowID = fpsSelectedWindowID(),
           let readout = frameRate.readout(for: windowID) {
            fpsWindowStepper.integerValue = Int(readout.targetFps)
            fpsWindowValueLabel.stringValue = fpsValueText(readout.targetFps)
            fpsAutoButton.state = readout.autoEnabled ? .on : .off
            let m = pipeline.frameMetrics()
                .first { $0.windowID == windowID }
            fpsStatusLabel.stringValue = frameRate.statsText(
                windowID: windowID,
                decodeFps: m?.decodedFps,
                queueDepth: m.map { $0.queueDepth },
                latencyMs: m?.lastArrivalToDisplayMs)
        } else {
            fpsWindowStepper.integerValue = Int(frameRate.globalDefaultFps)
            fpsWindowValueLabel.stringValue =
                fpsValueText(frameRate.globalDefaultFps)
            fpsAutoButton.state = .off
            fpsStatusLabel.stringValue = L10n.t("video.fps.noWindow")
        }
    }

    /// The popup title for a presented window: the Host's title (host
    /// data, rendered as-is — the same convention as the video window
    /// titles) or the short window id as the honest fallback.
    private func fpsWindowTitle(_ windowID: String) -> String {
        let title = windowGraph.record(for: windowID)?.title ?? ""
        if !title.isEmpty { return title }
        return String(windowID.prefix(8))
    }

    // MARK: Actions (each performs a real effect)

    @objc private func connectAction() {
        guard let (host, port) = Self.parseHostAddress(hostAddressField.stringValue) else {
            stateLabel.stringValue = L10n.t("status.invalidAddress")
            NSSound.beep()
            return
        }
        preferences.hostAddress = host
        preferences.hostPort = port
        client.connect(host: host, port: port)
    }

    @objc private func disconnectAction() {
        client.disconnect()
    }

    /// Shows/hides the Keyboard Shortcuts settings section (RW-C-004).
    @objc private func toggleShortcutsSection() {
        shortcutsSection.isHidden.toggle()
    }

    @objc private func submitCodeAction() {
        let code = pairingCodeField.stringValue
            .trimmingCharacters(in: .whitespaces)
        guard SignalingClient.isValidPairingCodeFormat(code) else {
            stateLabel.stringValue = L10n.t("pairingCode.invalid")
            NSSound.beep()
            return
        }
        pairingCodeField.stringValue = ""
        client.submitPairingCode(code)
    }

    // MARK: Remembered hosts (task RW-C-014, role C-SEC)

    /// FR-10 / Stage-11: "remember on successful pairing" — once the
    /// Host ACCEPTS the pairing, persist the host identity (the name
    /// from the pairing challenge + the endpoint the user connected
    /// to) and the derived §9.3 session key to the Keychain (the
    /// secure store — never a plaintext file, never UserDefaults,
    /// never a log). A re-pairing UPSERTS: the same host account
    /// refreshes its material (the session key is re-derived from the
    /// fresh code). Identity-only when no session key is available
    /// yet (should not happen: the key is set before the state lands
    /// in `.paired`).
    private func rememberHostOnPairing(_ state: SignalingState) {
        guard state == .paired, let hostName = client.hostName else {
            return
        }
        _ = rememberedHosts.remember(
            hostName: hostName,
            address: preferences.hostAddress,
            port: preferences.hostPort,
            sessionKeyHex: client.mediaSessionKey)
        refreshRememberedHostsUI()
    }

    /// "Remembered Hosts" header + the HONEST hint (a reconnect still
    /// requires the fresh 6-digit code — the v0.1.0 protocol has no
    /// host-issued long-lived credential) + one row per remembered
    /// host (identity label + Connect + Forget). HIDDEN while the
    /// store is empty (no fake rows — plan rule 6). Code-reviewed
    /// AppKit (headless CLT, no display).
    private func makeRememberedHostsSection() -> NSStackView {
        let headerLabel = makeLabel(L10n.t("hosts.title"), bold: true)
        rememberedHostsHintLabel = makeLabel(L10n.t("hosts.hint"))
        rememberedHostsHintLabel.textColor = .secondaryLabelColor
        rememberedHostsHintLabel.lineBreakMode = .byWordWrapping
        rememberedHostsHintLabel.preferredMaxLayoutWidth = 480
        rememberedHostsRows = NSStackView()
        rememberedHostsRows.orientation = .vertical
        rememberedHostsRows.alignment = .leading
        rememberedHostsRows.spacing = 6
        let section = NSStackView(views: [headerLabel, rememberedHostsHintLabel,
                                          rememberedHostsRows])
        section.orientation = .vertical
        section.alignment = .leading
        section.spacing = 6
        section.isHidden = true
        rememberedHostsSection = section
        return section
    }

    /// Rebuild the per-host rows (one row per remembered host: the
    /// identity label + Connect + Forget). Called at launch, after
    /// remember/forget, and on every state change (the Connect
    /// enablement follows the session: enabled iff DISCONNECTED — a
    /// live session is never torn down by a reconnect click).
    private func refreshRememberedHostsUI() {
        let hosts = rememberedHosts.hosts
        rememberedHostsSection.isHidden = hosts.isEmpty
        for view in rememberedHostsRows.arrangedSubviews {
            rememberedHostsRows.removeArrangedSubview(view)
            view.removeFromSuperview()
        }
        hostConnectButtons.removeAll()
        hostForgetButtons.removeAll()
        let idle = client.state == .disconnected
        for host in hosts {
            let label = makeLabel(
                "\(host.hostName) — \(host.address):\(host.port)")
            let connect = makeButton(L10n.t("hosts.connect"),
                                     action: #selector(rememberedHostConnectAction(_:)))
            let forget = makeButton(L10n.t("hosts.forget"),
                                    action: #selector(rememberedHostForgetAction(_:)))
            connect.isEnabled = idle
            forget.isEnabled = true
            let row = NSStackView(views: [label, connect, forget])
            row.orientation = .horizontal
            row.spacing = 8
            rememberedHostsRows.addArrangedSubview(row)
            hostConnectButtons.append(connect)
            hostForgetButtons.append(forget)
        }
    }

    /// "Connect to a remembered host": the model uses the STORED
    /// identity to open the connection. HONEST outcome: the Host
    /// challenges and the pairing code field prompts for the FRESH
    /// 6-digit code (the stored material never auto-pairs — see the
    /// model's header + docs/STATUS.md). The stored endpoint is also
    /// pre-filled in the address field + Preferences (one click = the
    /// remembered identity). Gated outcomes are surfaced, never a
    /// silent no-op (plan rule 6).
    @objc private func rememberedHostConnectAction(_ sender: NSButton) {
        guard let index = hostConnectButtons.firstIndex(where: { $0 === sender }),
              index < rememberedHosts.hosts.count else { return }
        let host = rememberedHosts.hosts[index]
        switch rememberedHosts.connectToRemembered(accountID: host.accountID) {
        case .connecting:
            hostAddressField.stringValue = "\(host.address):\(host.port)"
            preferences.hostAddress = host.address
            preferences.hostPort = host.port
        case .notFound:
            NSSound.beep()
        case .notIdle:
            stateLabel.stringValue = L10n.t("hosts.busy")
            NSSound.beep()
        case .noClient:
            NSSound.beep()
        }
        refreshUI()
    }

    /// "Forget a host": deletes the Keychain item (the secure store —
    /// SecItemDelete in the real store; the secret is gone, and the
    /// idempotent delete keeps an already-forgotten host an honest
    /// no-op) and drops the row. Reversible: the host can be paired
    /// again (fresh code) and is remembered again on acceptance.
    @objc private func rememberedHostForgetAction(_ sender: NSButton) {
        guard let index = hostForgetButtons.firstIndex(where: { $0 === sender }),
              index < rememberedHosts.hosts.count else { return }
        let accountID = rememberedHosts.hosts[index].accountID
        _ = rememberedHosts.forget(accountID: accountID)
        refreshRememberedHostsUI()
    }

    /// Launch the selected catalog entry by its stable `app_id` only
    /// (FR-09: the client shows the catalog; the user launches one by
    /// name/app_id; FR-02: the client never sends paths or commands).
    /// The MODEL is the gate (task RW-C-013 — the same pattern as the
    /// RW-C-011 RESIZE gate): PAIRED-ONLY + the Host's HELLO must
    /// advertise the `launch` capability + the entry must be known and
    /// available. One click, one `launch_app` — no retry, no auto-
    /// resend; the host's typed `launch_result` is applied to the model
    /// via `onLaunchResult` (success: the app's windows arrive through
    /// the EXISTING host-driven window lifecycle path — this handler
    /// touches no window; failure: the host's message is shown verbatim
    /// in the row status, no auto-retry).
    @objc private func launchAction() {
        guard let appID = selectedAppID() else {
            catalogStatusLabel.stringValue = L10n.t("catalog.launchBlocked")
            NSSound.beep()
            return
        }
        switch model.launch(appID: appID) {
        case .sent:
            refreshCatalogUI()
        case .gated:
            // Paired but the Host did not advertise `launch` (or the
            // session dropped between selection and click): surface the
            // state instead of a silent no-op (rule 6).
            catalogStatusLabel.stringValue = client.state == .paired
                ? L10n.t("catalog.launchUnsupported")
                : L10n.t("catalog.launchBlocked")
            NSSound.beep()
        case .unavailable:
            catalogStatusLabel.stringValue = L10n.t("catalog.launchBlocked")
            NSSound.beep()
        }
    }

    // MARK: Catalog close (FR-12, PROTOCOL §11)

    /// The per-row Close button (2nd column): asks the Host to
    /// gracefully close the row's app (the Host posts a normal close —
    /// the application decides how to quit; v1 is graceful-only, no
    /// force-terminate). The MODEL is the gate (paired-only + the app
    /// open + no close in flight): one click, one `close_app` (a fresh
    /// `request_id` each click) — no retry, no auto-resend (PROTOCOL
    /// §10 discipline, the same as launch / power). On the host's
    /// `ok` the row is KEPT until the host's existing `app_status`
    /// `closed` sweep (no optimistic clear); on failure the host's
    /// safe message is surfaced in the row status and the button is
    /// re-enabled (the app is still running). The app's video windows
    /// close automatically via the EXISTING `window_remove` path once
    /// the app exits — this handler touches no window (one writer).
    /// NOT RUN headless (AppKit; the CLT has no display).
    @objc private func closeAction(_ sender: NSButton) {
        let row = sender.tag
        guard row >= 0, row < visibleCatalogEntries.count else { return }
        let appID = visibleCatalogEntries[row].appID
        switch closeModel.close(appID: appID) {
        case .sent:
            refreshCatalogUI()
        case .gated:
            // The session dropped between the refresh and the click:
            // surface the state instead of a silent no-op (rule 6).
            catalogStatusLabel.stringValue = L10n.t("catalog.closeBlocked")
            NSSound.beep()
        case .notOpen:
            // The app closed (or was never started) between the
            // refresh and the click (the model is the backstop).
            catalogStatusLabel.stringValue = L10n.t("catalog.closeNotOpen")
            NSSound.beep()
        case .alreadyPending:
            // One request, one result: nothing is resent.
            refreshCatalogUI()
        }
    }

    /// Host `close_app_result` (FR-12, PROTOCOL §11): the typed reply
    /// to our `close_app` — applied to the close model (ok keeps the
    /// row until the authoritative `app_status` `closed` sweep; a
    /// failure is surfaced in the row status + the close is
    /// retryable). The row status + the Close button's enabled state
    /// are re-mirrored by the catalog refresh (the view-for pass reads
    /// the close model per row).
    private func handleCloseAppResult(_ result: CloseAppResult) {
        closeModel.applyCloseResult(result)
        refreshCatalogUI()
    }

    // MARK: Catalog favorites (HI-BOX-FAV-01)

    /// The host identity for favorites: the SAME key the Remembered
    /// Hosts feature uses (`hostName|address:port` —
    /// `RememberedHostsModel.accountID`), so a favorites list follows
    /// the remembered-host identity exactly (the same host at a
    /// different endpoint = a different list). Unpaired (no host name
    /// yet) ⇒ the empty key, which has no favorites (an honest empty
    /// state — the section is hidden unpaired anyway).
    private func currentHostKey() -> String {
        guard let hostName = client.hostName else { return "" }
        return RememberedHostsModel.accountID(
            hostName: hostName,
            address: preferences.hostAddress,
            port: preferences.hostPort)
    }

    /// The rows the catalog table shows: the model's search-filtered +
    /// sorted entries, further restricted to the CURRENT host's
    /// favorites when the filter checkbox is on (favorites ∩ search
    /// match). A favorite whose app left the host's catalog simply has
    /// no row (stale favorites are inert — the filter is a pure
    /// `filter` over live entries, never a lookup that can fail).
    private var visibleCatalogEntries: [AppEntry] {
        let base = model.visibleEntries
        guard favoritesFilterButton.state == .on else { return base }
        return FavoritesStore.applyFavoritesFilter(
            base, favorites: Set(favoritesStore.favorites(for: currentHostKey())))
    }

    /// The "Favorites" filter checkbox: re-filter the table + the
    /// count label (client-local — nothing is sent to the Host).
    @objc private func favoritesFilterToggled() {
        refreshCatalogUI()
    }

    /// The per-row star: toggle membership for the CURRENT host (one
    /// store mutation; the store persists it; the row's star is
    /// re-mirrored by the reload). Client-local — no packet goes out,
    /// so the star works regardless of the `launch` capability gate.
    /// With the filter on, unfavoriting a visible row removes it from
    /// the table (the filter semantics — honest, not hidden).
    @objc private func toggleFavoriteAction(_ sender: NSButton) {
        let row = sender.tag
        guard row >= 0, row < visibleCatalogEntries.count else { return }
        let appID = visibleCatalogEntries[row].appID
        favoritesStore.toggle(appID, for: currentHostKey())
        refreshCatalogUI()
    }

    // MARK: Power actions (task RW-C-010, FR-08 client)

    /// Sleep control: CONFIRMATION DIALOG FIRST (names the PC + the
    /// effect), the `system_power_request` (action SLEEP) goes out only
    /// on CONFIRM. CANCEL sends NOTHING (the model never sends on
    /// cancel — there is no code path that does).
    @objc private func sleepAction() {
        presentPowerConfirmation(.sleep)
    }

    /// Shut Down control: same flow, action SHUTDOWN — the
    /// confirmation additionally warns that unsaved data will be lost
    /// (the v0.1.0 host result carries no unsaved-data field, so this
    /// is the honest generic warning for the shutdown effect).
    @objc private func shutDownAction() {
        presentPowerConfirmation(.shutdown)
    }

    /// The confirmation flow (both power controls). `powerModel.begin`
    /// builds the dialog content (PC name + effect warning) BEFORE any
    /// packet; unpaired (or a request already in flight) it returns
    /// `nil` and nothing is sent — the state is surfaced, not a silent
    /// no-op (plan rule 6). The dialog is AppKit (NSAlert) —
    /// code-reviewed headless; the model half is unit-tested.
    private func presentPowerConfirmation(_ action: RWPowerAction) {
        powerStatusLabel.stringValue = ""
        guard let confirmation = powerModel.begin(action: action) else {
            powerStatusLabel.stringValue = L10n.t("power.unavailable")
            NSSound.beep()
            return
        }
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = confirmation.title
        alert.informativeText = confirmation.message
        alert.addButton(withTitle: L10n.t("power.confirm"))
        alert.addButton(withTitle: L10n.t("power.cancel"))
        let response = alert.runModal()
        if response == .alertFirstButtonReturn {
            // CONFIRM: exactly one system_power_request (the right
            // action). No auto-retry — the result is reported when it
            // arrives (handleSystemPowerResult).
            if powerModel.confirm() {
                powerStatusLabel.stringValue = L10n.t("power.status.pending")
            } else {
                // The paired session dropped between begin and confirm:
                // the send was a no-op; surface it.
                powerStatusLabel.stringValue = L10n.t("power.unavailable")
                NSSound.beep()
            }
        } else {
            // CANCEL: NO packet is sent (the model only sends on
            // confirm); the controls return to idle.
            powerModel.cancel()
        }
    }

    /// Host `system_power_result` (the typed reply to the request we
    /// sent — one request → one result; previously dropped by the
    /// `SignalingClient`'s `default:` branch): REPORT it in the status
    /// line (the host's safe message verbatim). NO auto-retry — the
    /// model never resends; the user retries explicitly by invoking the
    /// control again (fresh confirmation + fresh request).
    private func handleSystemPowerResult(_ result: SystemPowerResult) {
        powerModel.applyResult(result)
        powerStatusLabel.stringValue = powerModel.statusText(for: result)
        if result.state != .accepted {
            NSSound.beep()
        }
    }

    // MARK: Synchronized resize + full-screen actions (task RW-C-011,
    // FR-04 client)

    /// The TARGET video window for the size affordances: the KEY video
    /// window (the user's focus is on it), else the first VISIBLE video
    /// window (windowID order — deterministic). The main application
    /// window is never a target (it is the control panel, not a
    /// presentation surface).
    private func targetVideoWindow() -> (windowID: String, window: NSWindow)? {
        if let key = NSApp.keyWindow,
           let surface = surfaces.values.first(where: { $0.window === key }) {
            return (surface.windowID, key)
        }
        for windowID in surfaces.keys.sorted() {
            guard let surface = surfaces[windowID],
                  surface.window.isVisible else { continue }
            return (windowID, surface.window)
        }
        return nil
    }

    /// "Resize Remote Window" (the synchronized resize, FR-04): send
    /// the DEBOUNCED `resize_request` for the target video window — its
    /// CURRENT local content size (points) converted to the Host's
    /// physical pixels at the window's own DPI scale (the inverse of
    /// the RW-C-007 mapping; the continuous drag only NOTED sizes via
    /// `windowDidResize` → `noteLocalResize` — no per-pixel packets).
    /// The Host resizes the remote window (SIZE-only, clamped,
    /// RW-H-020), acks with the APPLIED size (reported below), and its
    /// subsequent `window_update` re-announces the new geometry — the
    /// existing RW-C-007 path re-tracks the window (the new resting
    /// size). Gated outcomes (unpaired / no RESIZE capability / in
    /// flight / unchanged size) are surfaced, never silent (rule 6).
    @objc private func resizeRemoteWindowAction() {
        guard let (windowID, window) = targetVideoWindow(),
              let record = windowGraph.record(for: windowID) else {
            videoSizeStatusLabel.stringValue = L10n.t("video.resize.unavailable")
            NSSound.beep()
            return
        }
        // The window's current CONTENT size (points) — the local
        // (user-resized) size the Host is being asked to match.
        let size = window.contentRect(forFrameRect: window.frame).size
        resizeModel.noteLocalResize(size, for: windowID)
        switch resizeModel.commitResize(for: windowID, record: record, size: size) {
        case .sent:
            videoSizeStatusLabel.stringValue = resizeModel.statusText()
        case .gated:
            videoSizeStatusLabel.stringValue = L10n.t("video.resize.unavailable")
            NSSound.beep()
        case .inFlight:
            // A request is already in flight: the pending status is
            // the honest state (no duplicate request).
            videoSizeStatusLabel.stringValue = resizeModel.statusText()
            NSSound.beep()
        case .unchanged:
            // Same size as the last committed request: an honest no-op
            // (the debounce tail) — show the last reported state.
            videoSizeStatusLabel.stringValue = resizeModel.statusText()
        case .invalidSize:
            videoSizeStatusLabel.stringValue = L10n.t("video.resize.unavailable")
            NSSound.beep()
        }
    }

    /// "Full Screen" / "Exit Full Screen" (FR-04): toggle full-screen
    /// for the TARGET video window (the NSWindow toggle —
    /// code-reviewed headless; the redesigned SDK 27.2 AppKit exposes
    /// only `toggleFullScreen(_:)` — `enterFullScreen`/`exitFullScreen`
    /// were removed — so the single toggle call performs the direction
    /// the model decided). DOCUMENTED SCOPE: per video window — each
    /// remote window toggles independently and the video fills the
    /// screen (still aspect-fit letterboxed — the
    /// `VideoContentScale` transform, never stretched); the main
    /// application window is never full-screened. The per-window
    /// `WindowFullScreenState` machine decides enter/exit (windowed →
    /// enter; fullScreen → exit; a mid-transition window REFUSES a new
    /// command — the beep is the honest "already moving").
    @objc private func fullscreenAction() {
        guard let (windowID, window) = targetVideoWindow() else {
            videoSizeStatusLabel.stringValue =
                L10n.t("video.fullscreen.unavailable")
            NSSound.beep()
            return
        }
        let state = fullScreenState[windowID] ?? {
            let fresh = WindowFullScreenState()
            fullScreenState[windowID] = fresh
            return fresh
        }()
        guard state.toggleDecision() != nil else {
            // A full-screen transition is already in progress: no new
            // command (surface it, do not queue a second transition).
            NSSound.beep()
            return
        }
        // The model's decision (enter/exit) is the GATE; the toggle
        // performs it (AppKit toggles the window's actual direction —
        // the delegate notifications then confirm the model's state).
        window.toggleFullScreen(nil)
        videoSizeStatusLabel.stringValue = ""
    }

    /// "Crop to Fill" (P7, Area 8): toggle the TARGET video window's
    /// CROP presentation — the CENTERED aspect-fill crop (the frame
    /// FILLS the content rect; the symmetric overflow is cropped in
    /// the CLIENT presentation only). CLIENT-PRESENTATION ONLY: no
    /// host pixels are cropped, the Host window is never resized, and
    /// NO packet is sent (the Host HWND geometry stays constant; the
    /// synchronized-resize button remains the only resize path). The
    /// toggle re-renders the retained last frame under the new
    /// transform (`VideoSurfaceView.setCropMode`). Gated outcomes (no
    /// target window) are surfaced, never silent (rule 6).
    @objc private func cropToggleAction() {
        guard let (windowID, _) = targetVideoWindow(),
              let surface = surfaces[windowID] else {
            videoSizeStatusLabel.stringValue =
                L10n.t("video.crop.unavailable")
            NSSound.beep()
            cropButton.state = .off
            return
        }
        surface.setCropMode(cropButton.state == .on)
        videoSizeStatusLabel.stringValue = ""
    }

    /// Host `resize_ack` (the typed reply to our `resize_request`;
    /// previously dropped by the `SignalingClient`'s `default:`
    /// branch): apply it to the model + report the APPLIED (post-clamp)
    /// size in the status line (a clamp-down is the honest result —
    /// the Host may have applied a smaller size than requested). NO
    /// auto-retry: a failure is reported; the user retries by
    /// re-invoking the affordance (a fresh commit with the current
    /// size). The Host's subsequent `window_update` re-announces the
    /// new geometry — the existing RW-C-007 path re-tracks the window
    /// to the applied size (the new resting size); this handler does
    /// NOT resize the local NSWindow itself (one writer: the
    /// geometry-tracking path).
    private func handleResizeAck(_ ack: ResizeAck) {
        guard client.state == .paired else { return }
        resizeModel.applyAck(ack)
        videoSizeStatusLabel.stringValue = resizeModel.statusText()
        if !ack.ok {
            NSSound.beep()
        }
        refreshVideoSizeUI()
    }

    /// Refresh the "Remote Window Size" section (task RW-C-011):
    /// visible iff PAIRED + at least one video window is presented;
    /// the resize button enabled iff the model's gate holds (paired +
    /// the Host advertised RESIZE) and no request is in flight; the
    /// full-screen button's title/state follow the TARGET window's
    /// `WindowFullScreenState`; the crop checkbox (P7, Area 8) follows
    /// the TARGET window's crop mode (the surface owns the per-window
    /// state — presentation-only, the Host is untouched).
    private func refreshVideoSizeUI() {
        let paired = client.state == .paired
        let visible = paired && !surfaces.isEmpty
        videoSizeSection.isHidden = !visible
        guard visible else { return }
        resizeButton.isEnabled = resizeModel.controlsEnabled
            && !resizeModel.isInFlight
        if let (windowID, _) = targetVideoWindow(),
           let state = fullScreenState[windowID] {
            fullscreenButton.isEnabled = state.toggleDecision() != nil
            fullscreenButton.title = state.isFullScreen
                ? L10n.t("video.fullscreen.exitButton")
                : L10n.t("video.fullscreen.button")
        } else {
            fullscreenButton.isEnabled = false
            fullscreenButton.title = L10n.t("video.fullscreen.button")
        }
        if let (windowID, _) = targetVideoWindow(),
           let surface = surfaces[windowID] {
            cropButton.state = surface.cropEnabled ? .on : .off
        } else {
            cropButton.state = .off
        }
    }

    /// Accepts `host` or `host:port` (port 1...65535; default 47987).
    static func parseHostAddress(_ raw: String) -> (host: String, port: Int)? {
        let trimmed = raw.trimmingCharacters(in: .whitespaces)
        guard !trimmed.isEmpty else { return nil }
        let parts = trimmed.split(separator: ":")
        switch parts.count {
        case 1:
            return (String(parts[0]), Preferences.defaultHostPort)
        case 2:
            guard let port = Int(parts[1]), (1...65535).contains(port) else { return nil }
            return (String(parts[0]), port)
        default:
            return nil
        }
    }

    // MARK: UI refresh

    private func refreshUI() {
        let state = client.state
        // No stale launch state after the socket dies (input-state
        // discipline analog).
        if state == .disconnected {
            model.reset()
            model.searchText = ""
            searchField.stringValue = ""
            catalogStatusLabel.stringValue = ""
            // FR-12 (close_app): no in-flight close survives a
            // re-pairing (the same hygiene as the launch state above).
            closeModel.reset()
            // Power state goes with the session (task RW-C-010): no
            // pending power request survives a re-pairing.
            powerModel.reset()
            powerStatusLabel.stringValue = ""
            // FR-07/8.1: connection loss → reset tracked key state so
            // a key cannot remain logically pressed.
            shortcutsModel.service.reset()
            // FR-04 (task RW-C-011): resize state + per-window full-
            // screen state go with the session (the same hygiene as
            // the power / dismissal state) — no pending resize
            // request or full-screen state survives a re-pairing.
            resizeModel.reset()
            fullScreenState.removeAll()
            videoSizeStatusLabel.stringValue = ""
            // FR-06 (task RW-C-012): the frame-rate state goes with
            // the session too (the same hygiene as power / resize /
            // dismissal) — no target/policy/readout survives a
            // re-pairing.
            frameRate.reset()
            fpsPopupIDs = []
            fpsStatusLabel.stringValue = ""
        }
        stateLabel.stringValue = statusText(for: state)
        hostNameLabel.stringValue = client.hostName.map {
            L10n.t("host.name") + ": " + $0
        } ?? ""
        connectButton.isEnabled = state == .disconnected
        disconnectButton.isEnabled = state != .disconnected
        let codeEnabled = state == .pairing || state == .rejected || state == .locked
        pairingCodeField.isEnabled = codeEnabled
        submitCodeButton.isEnabled = codeEnabled
        hostAddressField.isEnabled = state == .disconnected
        // Power controls (task RW-C-010): PAIRED-ONLY (PROTOCOL §6) —
        // unpaired the section is hidden and the buttons disabled; the
        // model's gate is the backstop (nothing is ever sent unpaired).
        let paired = state == .paired
        powerSection.isHidden = !paired
        sleepButton.isEnabled = paired
        shutDownButton.isEnabled = paired
        // FR-10 / Stage-11 (task RW-C-014): the Remembered Hosts
        // section's Connect buttons follow the session state (enabled
        // iff DISCONNECTED — a live session is never torn down by a
        // reconnect click).
        refreshRememberedHostsUI()
        syncMediaChannel()
        refreshCatalogUI()
        refreshVideoSizeUI()
        // FR-06 (task RW-C-012): the section visibility follows the
        // paired state (unpaired → hidden; the reset above cleared
        // its state).
        refreshFpsUI()
        // Menu-bar (tray) presence (task HI-BOX-MENUBAR-TRAY): the
        // status line + item enablement follow the session state.
        refreshMenuBar()
    }

    private func statusText(for state: SignalingState) -> String {
        switch state {
        case .disconnected:
            return L10n.t("status.label") + ": " + L10n.t("status.disconnected")
        case .connecting:
            return L10n.t("status.label") + ": " + L10n.t("status.connecting")
        case .pairing:
            return L10n.t("status.label") + ": " + L10n.t("status.pairing")
        case .paired:
            return L10n.t("status.label") + ": " + L10n.t("status.paired")
        case .rejected, .locked:
            let key = state == .rejected ? "status.rejected" : "status.locked"
            // Machine error codes / kinds stay out of resources; the host's
            // safe_message is user-facing and is shown verbatim.
            var detail = ""
            if let result = client.lastPairingResult {
                detail = result.safeMessage.isEmpty ? result.errorCode : result.safeMessage
            }
            return L10n.t("status.label") + ": " + L10n.t(key)
                + (detail.isEmpty ? "" : ": " + detail)
        }
    }

    private func refreshCatalogUI() {
        let paired = client.state == .paired
        let hasEntries = model.entries.count > 0
        let listVisible = paired && hasEntries
        catalogSection.isHidden = !paired
        catalogFilterRow.isHidden = !listVisible
        catalogTableScroll.isHidden = !listVisible
        catalogLaunchRow.isHidden = !listVisible
        if paired {
            // HI-BOX-FAV-01: with the Favorites filter on, the count
            // label reflects the SHOWN rows (favorites ∩ search);
            // zero shown rows get the favorites-specific empty state.
            // Without it, the behavior is unchanged (total count).
            if favoritesFilterButton.state == .on {
                let shown = visibleCatalogEntries.count
                catalogCountLabel.stringValue = shown > 0
                    ? String(shown) + " " + L10n.t("catalog.available")
                    : L10n.t("catalog.favoritesEmpty")
            } else {
                catalogCountLabel.stringValue = hasEntries
                    ? String(model.entries.count) + " " + L10n.t("catalog.available")
                    : L10n.t("catalog.empty")
            }
        }
        refreshTableRows()
    }

    /// Rebuild the table and re-validate the selection after a wholesale
    /// catalog replacement (onCatalog may fire with a selection live):
    /// keep the selection if the app survives the refresh, else clear it.
    private func refreshTableRows() {
        let previousAppID = selectedAppID()
        catalogTable.reloadData()
        if let appID = previousAppID,
           let index = visibleCatalogEntries.firstIndex(where: { $0.appID == appID }) {
            catalogTable.selectRowIndexes(IndexSet(integer: index),
                                          byExtendingSelection: false)
        } else {
            catalogTable.deselectAll(nil)
        }
        refreshLaunchButton()
    }

    private func refreshLaunchButton() {
        let appID = selectedAppID()
        let available = appID.flatMap { model.entry(for: $0)?.available } ?? false
        // PAIRED-ONLY + CAPABILITY-GATED (task RW-C-013 — the same gate
        // as the RW-C-011 RESIZE affordance: the model reads the
        // Host's HELLO; unpaired, or a HELLO without `launch` ⇒
        // disabled, and the model backstop keeps the packet off the
        // wire anyway).
        launchButton.isEnabled = model.launchControlsEnabled && available
    }

    private func selectedAppID() -> String? {
        let row = catalogTable.selectedRow
        guard row >= 0, row < visibleCatalogEntries.count else { return nil }
        return visibleCatalogEntries[row].appID
    }

    private func handleAppStatus(_ status: AppStatus) {
        if status.state == .closed, let entry = model.entry(for: status.appID) {
            catalogStatusLabel.stringValue =
                entry.displayName + ": " + L10n.t("catalog.closed")
        }
        model.applyAppStatus(status)
        // FR-12: the SAME sweep is the authoritative "the app is gone"
        // signal for the close state machine (PROTOCOL §11) — it
        // clears the in-flight close (the row flips to idle, after
        // which the Close button is simply disabled: the app is no
        // longer open).
        closeModel.applyAppStatus(status)
        refreshCatalogUI()
    }

    // MARK: Table data source / delegate

    func numberOfRows(in tableView: NSTableView) -> Int {
        visibleCatalogEntries.count
    }

    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?,
                   row: Int) -> NSView? {
        guard let tableColumn,
              row >= 0, row < visibleCatalogEntries.count else { return nil }
        let entry = visibleCatalogEntries[row]
        // HI-BOX-FAV-01: the per-row star (icon-only, borderless; the
        // filled star = favorited for the current host). The tag
        // carries the row (view reuse re-points it every pass).
        if tableColumn.identifier == Self.catalogFavoritesColumnID {
            let identifier = NSUserInterfaceItemIdentifier("catalog.favcell")
            let button: NSButton
            if let reused = tableView.makeView(withIdentifier: identifier, owner: self)
                as? NSButton {
                button = reused
            } else {
                let fresh = NSButton()
                fresh.identifier = identifier
                fresh.isBordered = false
                fresh.imageScaling = .scaleProportionallyDown
                fresh.target = self
                fresh.action = #selector(toggleFavoriteAction(_:))
                button = fresh
            }
            button.tag = row
            let favorite = favoritesStore.isFavorite(entry.appID,
                                                     for: currentHostKey())
            button.image = NSImage(systemSymbolName: favorite ? "star.fill" : "star",
                                   accessibilityDescription: L10n.t("catalog.favorites"))
            return button
        }
        // FR-12 (close_app, PROTOCOL §11): the per-row Close button
        // (2nd column). The tag carries the row (view reuse re-points
        // it every pass, like the star cell). The ENABLED state comes
        // from the close model (paired + the app open + no close in
        // flight); while a close is pending or the host's ok is
        // awaiting the `app_status` closed sweep the button is
        // disabled — the sweep then flips the row to idle, after which
        // it is simply disabled again (the app is no longer open).
        if tableColumn.identifier == Self.catalogCloseColumnID {
            let identifier = NSUserInterfaceItemIdentifier("catalog.closecell")
            let button: NSButton
            if let reused = tableView.makeView(withIdentifier: identifier, owner: self)
                as? NSButton {
                button = reused
            } else {
                let fresh = NSButton(title: L10n.t("catalog.close"),
                                     target: self,
                                     action: #selector(closeAction(_:)))
                fresh.identifier = identifier
                button = fresh
            }
            button.tag = row
            button.title = L10n.t("catalog.close")
            button.isEnabled = closeModel.closeEnabled(appID: entry.appID)
            return button
        }
        let identifier = NSUserInterfaceItemIdentifier("catalog.cell")
        let label: NSTextField
        if let reused = tableView.makeView(withIdentifier: identifier, owner: self)
            as? NSTextField {
            label = reused
        } else {
            let fresh = NSTextField(labelWithString: "")
            fresh.identifier = identifier
            fresh.lineBreakMode = .byTruncatingTail
            label = fresh
        }
        if tableColumn.identifier == Self.catalogNameColumnID {
            label.stringValue = entry.displayName
            // Unavailable entries are dimmed (the host reports them as
            // unavailable; the Launch button stays disabled for them).
            label.textColor = entry.available ? .labelColor : .secondaryLabelColor
        } else {
            let (text, color) = statusDisplay(for: entry)
            label.stringValue = text
            label.textColor = color
        }
        return label
    }

    /// Per-row availability + launch state (FR-01/FR-02). The client
    /// shows what the host reports — `started` stays `started` until
    /// the host says more; nothing is invented. While a close is in
    /// flight (FR-12) the close state machine takes over the row
    /// status: `pendingResult` shows "Closing…", a failure shows the
    /// host's safe message (the app is still running — the Close
    /// button is re-enabled), and the host's `ok` KEEPS the row as-is
    /// until the existing `app_status` `closed` sweep flips it to
    /// idle (no optimistic clear).
    private func statusDisplay(for entry: AppEntry) -> (String, NSColor) {
        guard entry.available else {
            return (L10n.t("catalog.unavailable"), .secondaryLabelColor)
        }
        switch closeModel.closeState(for: entry.appID) {
        case .pendingResult:
            return (L10n.t("catalog.closing"), .labelColor)
        case .failed(let message):
            return (String(format: L10n.t("catalog.closeFailed"), message), .labelColor)
        case .idle, .closing:
            break // .closing (ok, awaiting the sweep) keeps the row as-is
        }
        switch model.launchState(for: entry.appID) {
        case .idle:
            return ("", .labelColor)
        case .launching:
            return (L10n.t("catalog.launching"), .labelColor)
        case .started:
            return (L10n.t("catalog.started"), .labelColor)
        case .running:
            return (L10n.t("catalog.running"), .labelColor)
        case .failed(let message):
            return (String(format: L10n.t("catalog.failed"), message), .labelColor)
        }
    }

    func tableViewSelectionDidChange(_ notification: Notification) {
        refreshLaunchButton()
    }

    // MARK: Search field (live filtering)

    func controlTextDidChange(_ notification: Notification) {
        guard (notification.object as? NSTextField) === searchField else { return }
        model.searchText = searchField.stringValue
        refreshTableRows()
    }

    // MARK: Media channel (RW-C-003)

    /// Manage the §9 media channel against the session state. PAIRED +
    /// the reconnect controller idle → start (the first channel at
    /// pairing, or a fresh start after a re-pairing). NOT paired →
    /// stop (the full session teardown). While the controller is
    /// active / mid-reconnect / media-lost it owns the next step —
    /// this function never races it (task RW-C-015). The handshake
    /// proves the §9.3 session key without transmitting it; the session
    /// key itself never leaves these objects and is never logged
    /// (content policy).
    private func syncMediaChannel() {
        if client.state == .paired {
            if mediaReconnect.state == .idle {
                mediaReconnect.start()
            }
        } else {
            stopMediaChannel()
        }
        refreshMediaLabel()
    }

    /// Build a FRESH media channel (the initial pairing connection OR a
    /// bounded reconnect, task RW-C-015):
    /// - a FRESH `MediaStreamState` — the Host restarts its per-Conn
    ///   GCM packet_counters at 0 on every (re)connection (RW-H-023),
    ///   so the client's per-window counters restart at 0 here to
    ///   match (CRITICAL: if they disagreed, every GCM tag would fail);
    /// - every window known from the control channel RE-REGISTERED
    ///   (the Host does NOT re-announce windows on a media
    ///   re-connection);
    /// - the decode pipeline RESET (`pipeline.resetDecoders()` — fresh
    ///   VideoToolbox sessions, ready for the re-connection's first
    ///   packet, which MUST be a keyframe per §9.5; the video
    ///   NSWindows + their held last frame stay up — no mid-GOP
    ///   resume);
    /// - the channel wired to feed the pipeline and report lifecycle
    ///   back to the `MediaReconnectController`.
    /// The §9.2 handshake is (re)done with the EXISTING session key
    /// (derived once on pairing) — NO re-pairing.
    private func buildMediaChannel() -> MediaChannel? {
        guard let sessionKeyHex = client.mediaSessionKey,
              let rawSessionKey = try? MediaKeys.rawSessionKey(fromHex: sessionKeyHex)
        else {
            return nil   // no key: the controller reports mediaLost
        }
        let state = MediaStreamState(sessionKeyHex: sessionKeyHex)
        for record in windowGraph.allRecords {
            do {
                _ = try state.register(windowID: record.windowID)
            } catch {
                // Key derivation for this window failed (should not
                // happen with a well-formed session key): skip the
                // window — never a crash (FR-13).
                continue
            }
        }
        // Decode-state reset (fresh VT sessions; the sinks — the video
        // NSWindows — are NOT closed; their last frame stays held).
        pipeline.resetDecoders()
        let channel = MediaChannel(host: preferences.hostAddress,
                                   sessionKey: rawSessionKey,
                                   state: state)
        channel.onOpen = { [weak self] in
            DispatchQueue.main.async {
                self?.mediaReconnect.noteChannelOpen(channel: channel)
                // P8b: the epoch-start marker + the BOUNDED delivery-
                // stats sampling (design note §5 rule 3 / §9 item 4):
                // `media.channel_open` / `media.channel_close` bracket
                // the connection epoch so the stats lines are
                // attributable to it (the counters reset per epoch).
                AppController.mediaLog.info("media.channel_open")
                AppController.mediaTelemetryLog.log("media.channel_open")
                self?.startMediaStatsSampling(channel: channel)
                // The §9.2 handshake succeeded: the channel is OPEN.
                // noteChannelOpen only restarts the attempt budget (it
                // fires no state change and onStateChange is not wired),
                // so refresh here — otherwise the "Connecting..."
                // (attempt-in-progress) label persists even with the
                // channel open (task HI-BOX-UI-FIX, defect B).
                self?.refreshMediaLabel()
            }
        }
        channel.onFrame = { [weak self] frame in
            // Arrives on the channel's queue — feed decode on the
            // window's OWN serial decode queue (tasks
            // FIX-DECODE-OFF-MAIN P0 + FIX-DECODE-THROUGHPUT-P1:
            // per-windowID registry — per-stream ordering preserved,
            // cross-window feeds parallel; pre-P1 the ONE shared queue
            // head-of-line-stalled every stream behind a slow one's VT
            // backpressure). Pre-P0 this hopped onto the MAIN thread:
            // VTDecompressionSessionDecodeFrame applies synchronous
            // backpressure (7-24 s blocks per frame under the slow
            // AppleAVD HW decoder), which FROZE THE MAIN RUNLOOP — UI
            // freeze + decode collapse + latency + the harness "hang".
            // Presentation/render stays on the main thread (the
            // pipeline's output handler hops noteDecode ->
            // VideoFrameSink.present onto main — unchanged).
            self?.decodeQueue(for: frame.windowID).async {
                self?.pipeline.feed(windowID: frame.windowID,
                                    payload: frame.payload,
                                    isKeyframe: frame.isKeyframe,
                                    frameSeq: frame.frameSeq)
            }
        }
        channel.onClosed = { [weak self] reason in
            DispatchQueue.main.async {
                // P8b: the epoch-end telemetry — the FINAL delivery +
                // integrity summary with the typed close reason (design
                // note §5 rule 3: the client logs channel open/close
                // with the typed reason). The reason's associated values
                // are machine-level by construction (framing detail /
                // transport error text / stream ids) — content policy:
                // counters + machine IDs ONLY, never keys/nonces/
                // payloads/window titles. The channel's own snapshot
                // survives the close (the channel retains its stream
                // state). Logged exactly once per channel (the channel's
                // `reportClosed` fires at most once).
                let detail = channel.deliverySnapshot().logDetail
                let reasonText = reason.map { String(describing: $0) } ?? "clean"
                AppController.mediaLog.info(
                    "media.channel_close reason=\(reasonText, privacy: .public) \(detail, privacy: .public)")
                AppController.mediaTelemetryLog.log("media.channel_close reason=\(reasonText) \(detail)")
                self?.stopMediaStatsSampling(for: channel)
                self?.handleMediaChannelClosed(channel: channel,
                                               reason: reason)
            }
        }
        streamState = state
        return channel
    }

    /// The media channel this controller built reported a close:
    /// - `nil` reason = a clean self-initiated close (session teardown
    ///   via `stopMediaChannel`) — the controller already reset.
    /// - a §9.6 reason = a media-channel failure (socket close, GCM
    ///   tag, framing, handshake reject) while the session may still be
    ///   PAIRED — the signaling connection is architecturally
    ///   separate. Free the closed channel's stream state (the
    ///   reconnect builds a fresh one — its per-window counters
    ///   restart at 0, matching the Host) and hand the failure to the
    ///   `MediaReconnectController` (the bounded retry / the honest
    ///   media-lost transition). The video windows themselves STAY
    ///   (frozen on their last frame): the re-connection resumes them
    ///   from a fresh keyframe (task RW-C-015).
    private func handleMediaChannelClosed(channel: MediaChannel,
                                          reason: MediaChannel.ClosedReason?) {
        guard mediaReconnect.currentChannel === channel else { return }
        if reason != nil {
            streamState = nil
            mediaReconnect.noteChannelClosed(channel: channel,
                                             reason: reason)
        }
        refreshMediaLabel()
    }

    // MARK: P8b media delivery telemetry (os_log — the client's only
    // log surface; design note §5/§9 item 4)

    /// Start the BOUNDED delivery-stats sampling for a channel that
    /// just opened: one `media.delivery_stats` line per ~2 s (the
    /// design note §9 item 4 cadence bound — never a per-frame log).
    /// The sampler is PER-CHANNEL: a stale sampler for a previous
    /// channel is replaced (the reconnect path builds a fresh channel
    /// per attempt), and the close event stops it (with the final
    /// `media.channel_close` summary — logged by the channel wiring).
    private func startMediaStatsSampling(channel: MediaChannel) {
        mediaStatsTimer?.invalidate()
        mediaStatsChannel = channel
        let timer = Timer(timeInterval: 2.0, repeats: true) { [weak self, weak channel] _ in
            guard let self, let channel, channel.state == .open else {
                // The sampled channel closed (or went away) between
                // ticks — the close event owns the final summary; stop
                // this sampler quietly (a replaced sampler was already
                // invalidated by startMediaStatsSampling).
                self?.mediaStatsTimer?.invalidate()
                self?.mediaStatsTimer = nil
                self?.mediaStatsChannel = nil
                return
            }
            // Counters + machine-readable IDs ONLY (content policy):
            // the snapshot detail is bounded (<= 8 per-stream entries +
            // the capped marker) and carries no keys/nonces/payloads/
            // window titles.
            let detail = channel.deliverySnapshot().logDetail
            AppController.mediaLog.info("media.delivery_stats \(detail, privacy: .public)")
            AppController.mediaTelemetryLog.log("media.delivery_stats \(detail)")
        }
        // .common: keeps ticking during live resize / tracking (the
        // fpsTimer house pattern).
        RunLoop.main.add(timer, forMode: .common)
        mediaStatsTimer = timer
    }

    /// Stop the sampling when the SAMPLED channel closes (identity-
    /// guarded: a stale channel's close must never stop a newer
    /// channel's sampler — the re-pairing race). The final
    /// `media.channel_close` summary is logged by the channel wiring
    /// (the channel's own snapshot survives the close). Idempotent.
    private func stopMediaStatsSampling(for channel: MediaChannel) {
        guard mediaStatsChannel === channel else { return }
        mediaStatsChannel = nil
        mediaStatsTimer?.invalidate()
        mediaStatsTimer = nil
    }

    private func stopMediaChannel() {
        // The controller cancels any pending retry + self-closes the
        // current channel (it reports onClosed(nil); the stale guard
        // in handleMediaChannelClosed drops it).
        mediaReconnect.stop()
        streamState = nil
        pipeline.removeAll()   // closes every video NSWindow
        removeAllDecodeQueues() // task FIX-DECODE-THROUGHPUT-P1: the per-stream queue registry goes with the session
        windowGraph.reset()
        // Dismissal state + status line go with the session (task
        // RW-C-008): no pending request survives a re-pairing.
        dismissal.reset()
        setWindowStatus("", for: nil)
        // FR-04 (task RW-C-011): resize state + per-window full-screen
        // state go with the session too (this is the unpairing point
        // for EVERY exit from paired — disconnect, reject, lock).
        resizeModel.reset()
        fullScreenState.removeAll()
        // FR-06 (task RW-C-012): the frame-rate state goes with the
        // session (the host's per-window targets die with the
        // connection) — no target/policy/readout survives a re-pairing.
        frameRate.reset()
        fpsPopupIDs = []
        fpsStatusLabel.stringValue = ""
        surfaces.removeAll()
        // P7 (Area 8): the crop checkbox follows the (now gone)
        // per-window surface state — reset to the default OFF (the
        // section hides on the next refresh, but a stale checked box
        // would misrepresent the next session's default).
        cropButton.state = .off
    }

    // MARK: Multi-window presentation (RW-C-007, role C-WINDOWS)

    /// The client's primary-screen size in points (the anchor for the
    /// host → client geometry mapping).
    private var clientScreenSize: CGSize {
        (NSScreen.main ?? NSScreen.screens.first)?.frame.size ?? .zero
    }

    /// The target content frame for a record: the Host's (DPI-aware)
    /// geometry mapped to the client's primary screen
    /// (`RemoteWindowGeometry`) — never the screen center.
    private func windowFrame(for record: RemoteWindowRecord) -> NSRect {
        let geo = RemoteWindowGeometry.fromRecord(record,
                                                  clientScreenSize: clientScreenSize)
        return NSRect(origin: geo.origin, size: geo.size)
    }

    /// `window_announce` (control kind): the IDEMPOTENT UPSERT of the
    /// window lifecycle. The Host sends EVERY update (geometry,
    /// z-order, focus, state, modality, relationships) as a RE-SENT
    /// `window_announce` (the documented workaround for the wire
    /// `window_update` gap, RW-H-017), so the handler is
    /// create-if-new / update-in-place-if-known — never a duplicate:
    /// - NEW window: register the stream cipher, create ONE
    ///   `VideoSurfaceView` (NSWindow + CAMetalLayer) at the Host's
    ///   (DPI-aware) position, register the decode sink.
    /// - KNOWN window: update the EXISTING NSWindow in place (title +
    ///   frame). The stream cipher is re-registered ONLY when the
    ///   Host's capture surface changed (width/height/DPI — the Host's
    ///   `geometryChanged`: its capture/encoder session is recreated
    ///   and a new in-band keyframe is emitted, §9.5). The Host's
    ///   per-connection `packet_counter` does NOT reset on an
    ///   in-connection geometry recreate (PROTOCOL §9.4/§9.5 tie the
    ///   counter reset to (re)connection only), so
    ///   `MediaStreamState.register` is a counter-preserving idempotent
    ///   upsert (FIX-MEDIA-COUNTER-DESYNC): re-registering here refreshes
    ///   the decode pipeline without desyncing the GCM nonce. A
    ///   position-only or metadata re-announce needs neither (the Host
    ///   stream keeps running).
    /// Afterwards the full presentation plan is re-applied (z-order,
    /// modality blocking, visibility, key window).
    private func handleWindowAnnounce(_ announce: WindowAnnounce) {
        guard client.state == .paired else { return }
        let previous = windowGraph.record(for: announce.windowID)
        let incoming = RemoteWindowRecord(announce: announce)
        let needsCipherRegistration = previous == nil
            || incoming.captureSurfaceChanged(from: previous!)
        if needsCipherRegistration {
            if streamState != nil {
                do {
                    _ = try streamState?.register(windowID: announce.windowID)
                } catch {
                    // Key derivation for this window failed (should
                    // not happen with a well-formed session key):
                    // surface it, skip the window — never a crash
                    // (FR-13).
                    mediaStatusLabel.stringValue =
                        String(format: L10n.t("video.channel.failed"),
                               "stream registration")
                    return
                }
            }
            // streamState == nil: a media reconnect is in flight
            // (task RW-C-015) — the window is recorded in the graph
            // now; the next channel build re-registers its cipher
            // (fresh packet_counter = 0, matching the Host's per-Conn
            // reset).
        }
        windowGraph.upsert(incoming)
        // Title = the announced title, rendered as host data — only
        // the empty fallback is localized.
        let title = incoming.title.isEmpty
            ? L10n.t("video.window.fallbackTitle") : incoming.title
        if let surface = surfaces[announce.windowID] {
            // Re-announce of a known window: update the existing
            // NSWindow IN PLACE (idempotent upsert — no duplicate).
            surface.update(title: title, frame: windowFrame(for: incoming))
            // Issues #7/#8 (HI-BOX-CLIENT-INPUT-FPS-FIX): keep the
            // input inverse-mapping's DPI in sync with the record.
            surface.dpiScalePercent = incoming.dpiScalePercent
            if needsCipherRegistration {
                // Capture surface changed: fresh decode session (the
                // Host's recreation starts with a new in-band
                // keyframe, §9.5); the sink is the SAME surface.
                pipeline.register(windowID: announce.windowID,
                                  surface: surface)
            }
        } else {
            let surface = VideoSurfaceView(windowID: announce.windowID,
                                           title: title,
                                           frame: windowFrame(for: incoming))
            // Issues #7/#8 (HI-BOX-CLIENT-INPUT-FPS-FIX): the surface
            // inverse-maps captured mouse coordinates through its
            // aspect-fit letterbox rect; the DPI scales physical frame
            // px → logical wire coordinates.
            surface.dpiScalePercent = incoming.dpiScalePercent
            // Input capture (task RW-C-008): mouse/key events on this
            // NSWindow are routed (through the plan's modality
            // decision) as input_event to THIS window_id. The window's
            // close button is intercepted via the delegate below.
            // Code-reviewed AppKit (headless CLT, no display).
            // FR-08 8.1 (task RW-C-009): shortcut adaptation is wired
            // at the assembly point (the capture view calls
            // `ShortcutAdaptationPipeline.inputEvents` before
            // `onInput`). The decision supplier applies the SAME gate
            // as the routing below: adaptation only while the session
            // is paired AND this window's plan decision is `.route`
            // (a remote window is the active input target) — the
            // service sees exactly the events that reach the remote
            // app; Mac shortcuts behave normally locally otherwise.
            let id = surface.windowID
            surface.shortcutService = shortcutsModel.service
            let decision: () -> RemoteInputDecision? = { [weak self, id] in
                guard let self, self.client.state == .paired else {
                    return nil
                }
                return self.currentPlan?.inputDecision(for: id)
            }
            surface.shortcutInputDecision = decision
            surface.onInput = { [weak self] input in
                self?.routeInput(from: id, input: input)
            }
            surface.window.delegate = self
            // FR-04 (task RW-C-011): the per-window full-screen state
            // machine (the toggle decision; the AppController feeds it
            // the NSWindow full-screen delegate notifications).
            fullScreenState[id] = WindowFullScreenState()
            // P5 (D1e): the geometry-reframe guard — while this window
            // is full-screen or mid-transition, the host-geometry
            // reframe (surface.update(frame:), driven by re-announces /
            // window_update / applyPresentationPlan) must NOT setFrame
            // (frameRect(forContentRect:) returns the bare content rect
            // against a borderless window → titlebar loss + reposition
            // + a corrupted exit transition). The guard reads the SAME
            // per-window machine the delegate notifications feed.
            surface.geometryReframeGuard = { [weak self, id] in
                self?.fullScreenState[id]?.allowsGeometryReframe ?? true
            }
            // FR-06 (task RW-C-012): the window's frame-rate state
            // (its own target — the current global default — its own
            // auto policy; while paired the default is sent for it).
            frameRate.registerWindow(id)
            surfaces[announce.windowID] = surface
            pipeline.register(windowID: announce.windowID, surface: surface)
        }
        applyPresentationPlan()
        refreshVideoSizeUI()
        refreshFpsUI()
    }

    /// `window_update` (control kind, RW-C-007): a live PARTIAL field
    /// update (title/geometry/state/modal/visible/active/dpi) for a
    /// known window. The Host currently delivers updates as re-sent
    /// `window_announce` (upserted above); this route handles native
    /// `window_update` envelopes (previously dropped by the
    /// `SignalingClient`'s `default:` branch). A window never announced
    /// is an honest no-op (the Host only updates announced windows).
    private func handleWindowUpdate(_ update: WindowUpdate) {
        guard client.state == .paired,
              let previous = windowGraph.record(for: update.windowID) else {
            return
        }
        windowGraph.apply(update)
        guard let record = windowGraph.record(for: update.windowID),
              let surface = surfaces[update.windowID] else { return }
        if record.captureSurfaceChanged(from: previous) {
            // The Host recreated the capture session (new in-band
            // keyframe, §9.5 — NOT a counter reset: the Host's
            // per-connection packet_counter does not reset on an
            // in-connection geometry recreate, §9.4/§9.5): re-register
            // the cipher (a counter-preserving idempotent upsert,
            // FIX-MEDIA-COUNTER-DESYNC) and the fresh decode state;
            // the surface is the same NSWindow.
            if streamState != nil {
                do {
                    _ = try streamState?.register(windowID: update.windowID)
                } catch {
                    mediaStatusLabel.stringValue =
                        String(format: L10n.t("video.channel.failed"),
                               "stream registration")
                    return
                }
            }
            // streamState == nil (a media reconnect is in flight, task
            // RW-C-015): the surface change is already recorded in
            // the graph; the next channel build re-registers the
            // cipher + fresh decode state.
            pipeline.register(windowID: update.windowID, surface: surface)
        }
        let title = record.title.isEmpty
            ? L10n.t("video.window.fallbackTitle") : record.title
        surface.update(title: title, frame: windowFrame(for: record))
        // Issues #7/#8 (HI-BOX-CLIENT-INPUT-FPS-FIX): the update may
        // carry a new DPI — keep the input inverse-mapping in sync.
        surface.dpiScalePercent = record.dpiScalePercent
        applyPresentationPlan()
    }

    /// `window_remove` (control kind): tear down the window's
    /// presentation (`teardownPresentation` — idempotent, so a repeat
    /// `window_remove` for an already-torn-down window is a clean
    /// no-op).
    private func handleWindowRemove(_ remove: WindowRemove) {
        teardownPresentation(windowID: remove.windowID)
    }

    /// Tear down a window's presentation: discard the stream, erase
    /// the window from the relationship graph, close its NSWindow
    /// (idempotent), and re-apply the presentation plan — which
    /// releases the modality blocking on its parent and restores the
    /// parent's z-order and key state (Stage 3A: "restore the parent
    /// window's normal interaction state").
    ///
    /// Two callers:
    /// 1. `window_remove` (control kind) — the AUTHORITATIVE teardown
    ///    (for a pending AUXILIARY dismissal the presentation is kept
    ///    visible until this envelope; task RW-C-008).
    /// 2. `window_action_result` `ok` for a MAIN window's
    ///    `stop_streaming` (HI-BOX-CLIENT-FIXES, user E2E defect 1):
    ///    the host contract is stop-streaming-only — the PC window
    ///    stays on the desktop and only its stream stops, so the
    ///    `window_remove` that the auxiliary path waits for NEVER
    ///    comes for a main window; per that contract ("only its
    ///    stream stops, so the client tears down its presentation")
    ///    the `ok` is the teardown signal.
    ///
    /// IDEMPOTENT by construction: every per-state removal below is
    /// idempotent (documented on each — dict/lock removals, and
    /// `NSWindow.close` on an already-closed window is a no-op), so a
    /// second call for an already-torn-down window (e.g. a
    /// `window_remove` that arrives AFTER an ok-triggered teardown
    /// because the PC app was also closed via the catalog Close
    /// column, FR-12) is a clean no-op, not a crash or double
    /// removal.
    private func teardownPresentation(windowID: String) {
        streamState?.remove(windowID: windowID)
        windowGraph.remove(windowID: windowID)
        // Dismissal teardown (task RW-C-008): clear the pending
        // close/stop and the status line, if this window's.
        dismissal.resolve(windowID: windowID)
        if statusWindowID == windowID {
            windowStatusLabel.stringValue = ""
            statusWindowID = nil
        }
        surfaces.removeValue(forKey: windowID)
        // FR-04 (task RW-C-011): the window's full-screen state goes
        // with the window it describes.
        fullScreenState.removeValue(forKey: windowID)
        // FR-06 (task RW-C-012): the window's frame-rate state (target
        // + policy + readout) goes with the window it describes.
        frameRate.removeWindow(windowID)
        pipeline.remove(windowID: windowID) // closes the NSWindow
        // Task FIX-DECODE-THROUGHPUT-P1: the stream's decode-feed queue
        // goes with the window (the registry must not grow unboundedly).
        removeDecodeQueue(windowID: windowID)
        applyPresentationPlan()
        refreshVideoSizeUI()
        refreshFpsUI()
    }

    /// Apply the relationship graph's presentation plan to the video
    /// NSWindows (Stage 3A, client half) after EVERY graph mutation
    /// (announce upsert / window_update / window_remove):
    /// 1. position + size from the Host's (DPI-aware) geometry —
    ///    never center-stacked;
    /// 2. visibility: hidden/minimized/visible=false → `orderOut`,
    ///    otherwise the window participates in ordering;
    /// 3. z-order: host rank 0 = frontmost → the client stacks the
    ///    windows accordingly (dialogs above their parent);
    /// 4. modality: a window blocked by an open Host-side modal dialog
    ///    gets the hit-test-swallowing overlay (visible but
    ///    non-interactive);
    /// 5. key window: the plan's single key entry (frontmost modal →
    ///    frontmost active → frontmost visible) becomes key.
    /// Code-reviewed AppKit mapping of the model-level plan (headless
    /// CLT environment — no live display verification;
    /// docs/STATUS.md).
    private func applyPresentationPlan() {
        let plan = ModalWindowCoordinator(
            records: windowGraph.allRecords,
            clientScreenSize: clientScreenSize).plan
        currentPlan = plan  // input-routing gate (task RW-C-008)

        // 1. Frames (position + size) from the DPI-aware geometry.
        for record in windowGraph.allRecords {
            surfaces[record.windowID]?.update(frame: windowFrame(for: record))
        }
        // 2. Visibility.
        for entry in plan.entries {
            guard let window = surfaces[entry.windowID]?.window else { continue }
            if entry.isVisible {
                if !window.isVisible { window.orderFront(nil) }
            } else {
                window.orderOut(nil)
            }
        }
        // 3. Z-order, bottom-to-top: each visible window is ordered
        //    immediately above the one below it (plan zIndex 0 =
        //    topmost). The bottom-most is ordered front first; every
        //    following `.above` restacks the final order.
        var belowWindowNumber: Int?
        for entry in plan.entries.reversed() where entry.isVisible {
            guard let window = surfaces[entry.windowID]?.window else { continue }
            if let below = belowWindowNumber {
                window.order(.above, relativeTo: below)
            } else {
                window.orderFront(nil)
            }
            belowWindowNumber = window.windowNumber
        }
        // 4. Modality blocking (the overlay on the blocked parent).
        for entry in plan.entries {
            surfaces[entry.windowID]?
                .setInteractionBlocked(entry.isInteractionBlocked)
        }
        // 5. Key window (the dialog while modal; otherwise the active
        //    or frontmost visible window).
        if let keyID = plan.keyWindowID,
           let keyWindow = surfaces[keyID]?.window,
           keyWindow.isVisible {
            keyWindow.makeKeyAndOrderFront(nil)
        }
        // 6. Close affordance (task RW-C-008): disabled while a
        //    source-side close/stop is pending for the window.
        refreshCloseButtons()
    }

    // MARK: Input routing (task RW-C-008, FR-05 client half)

    /// Route one captured mouse/key event to the Host: the last applied
    /// presentation plan's modality decision gates it — a BLOCKED window
    /// (an open Host-side modal dialog) or a non-visible window emits
    /// NO input, and the plan's key window (frontmost modal → frontmost
    /// active → frontmost visible) always routes. A visible, unblocked,
    /// non-key window routes as well: the Host brings the target window
    /// to the foreground on every routed event (host RW-H-018) and
    /// re-announces the resulting z-order/active change, which the
    /// client then re-plans. `sendInput` is paired-only — unpaired
    /// sends nothing (the model-level paired check is a fast no-op in
    /// the common in-pairing state; the client is authoritative).
    private func routeInput(from windowID: String, input: InputEvent) {
        guard client.state == .paired,
              let plan = currentPlan,
              plan.inputDecision(for: windowID) == .route else { return }
        client.sendInput(input)
    }

    // MARK: Source-side dismissal (task RW-C-008, Stage 3A client half)

    /// Host `window_action_result` for a `window_action` this client
    /// sent (previously dropped by the `SignalingClient` `default:`
    /// branch): apply the dismissal semantics
    /// (`RemoteWindowDismissalCoordinator`) —
    /// - `ok` for a MAIN window's `stop_streaming` (HI-BOX-CLIENT-
    ///   FIXES, user E2E defect 1): the host contract is
    ///   stop-streaming-only — the PC window stays on the desktop, so
    ///   the authoritative `window_remove` never follows; the `ok` is
    ///   the teardown signal: the SAME teardown `window_remove` uses
    ///   runs now (idempotent — a late `window_remove` is a clean
    ///   no-op);
    /// - `ok` for an AUXILIARY window's `request_close`: the Host
    ///   accepted; the presentation STAYS visible until the
    ///   authoritative `window_remove` (status line: pending);
    /// - `denied`/`failed` (e.g. `close_refused`, `close_failed`): the
    ///   presentation STAYS visible (the Host never force-closes —
    ///   RW-H-019 — so the remote window is still there) and the host's
    ///   safe message is reported in the status line (non-disruptive;
    ///   the close affordance is re-enabled — the pending marker is
    ///   cleared by the coordinator).
    private func handleWindowActionResult(_ result: WindowActionResult) {
        guard client.state == .paired else { return }
        if let failure = dismissal.applyResult(result) {
            let message = failure.safeMessage.isEmpty
                ? failure.errorCode : failure.safeMessage
            setWindowStatus(String(format: L10n.t("video.close.failed"), message),
                            for: failure.windowID)
            NSSound.beep()
        } else {
            // MAIN-window stop_streaming confirmed (ok): the host
            // keeps the window on the desktop (stop-only contract),
            // so no window_remove will follow — tear the presentation
            // down NOW (the same idempotent path window_remove uses;
            // a late window_remove is then a clean no-op).
            for windowID in dismissal.takeTeardownWindowIDs() {
                teardownPresentation(windowID: windowID)
            }
            if dismissal.isPending(result.windowID) {
                setWindowStatus(L10n.t(pendingStatusKey(for: result.kind)),
                                for: result.windowID)
            }
        }
        refreshCloseButtons()
    }

    /// The close-button interception (task RW-C-008): a remote window's
    /// close NEVER just closes the local NSWindow silently. It sends the
    /// remote action — auxiliary window: `window_action request_close`
    /// (the host posts WM_CLOSE, the app decides); MAIN window:
    /// `window_action stop_streaming` (unshare ONLY — the host maps a
    /// main request_close to stop_streaming, so the client sends that
    /// directly; the remote app keeps running, the client never
    /// silently terminates it) — and the presentation stays visible
    /// until teardown: an AUXILIARY window waits for the
    /// authoritative `window_remove`; a MAIN window is torn down by
    /// the `stop_streaming` `ok` itself (the host's stop-only
    /// contract — no `window_remove` follows it; HI-BOX-CLIENT-FIXES,
    /// user E2E defect 1). Returning `false` keeps the
    /// window; the MAIN application window (and any non-video window)
    /// closes normally.
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        guard let surface = surfaces.values.first(where: { $0.window === sender })
        else { return true }
        guard let record = windowGraph.record(for: surface.windowID),
              let action = dismissal.beginClose(windowID: surface.windowID,
                                                role: record.role) else {
            // Unknown record (should not happen) or a close already
            // pending: stay visible, no duplicate remote request.
            return false
        }
        guard client.sendWindowAction(action) else {
            // Not paired (the surfaces are torn down with the media
            // channel, so this is defensive): clear the pending request
            // and surface the state instead of a silent no-op (rule 6).
            dismissal.resolve(windowID: surface.windowID)
            setWindowStatus(L10n.t("video.close.unavailable"),
                            for: surface.windowID)
            NSSound.beep()
            return false
        }
        setWindowStatus(L10n.t(pendingStatusKey(for: action.kind)),
                        for: surface.windowID)
        refreshCloseButtons()
        return false
    }

    /// The status text for a pending action: stop_streaming stops the
    /// share (unshare only); request_close asks the app to close.
    private func pendingStatusKey(for kind: RWWindowActionKind) -> String {
        kind == .stopStreaming ? "video.close.stopping" : "video.close.pending"
    }

    /// Set/clear the dismissal status line (task RW-C-008).
    private func setWindowStatus(_ text: String, for windowID: String?) {
        windowStatusLabel.stringValue = text
        statusWindowID = text.isEmpty ? nil : windowID
    }

    /// Enable/disable the video windows' close buttons to match the
    /// dismissal state (task RW-C-008): pending ⇒ disabled (no
    /// duplicate remote request; the coordinator already guards
    /// against one).
    private func refreshCloseButtons() {
        for (windowID, surface) in surfaces {
            surface.window.standardWindowButton(.closeButton)?.isEnabled =
                !dismissal.isPending(windowID)
        }
    }

    private func refreshMediaLabel() {
        let text: String
        if client.state != .paired {
            text = L10n.t("video.channel.idle")
        } else {
            switch mediaReconnect.state {
            case .mediaLost:
                // BOUNDED retries exhausted (task RW-C-015): the
                // HONEST terminal state — the user re-pairs
                // (Disconnect + Connect; the session key re-derives).
                text = L10n.t("video.channel.mediaLost")
            case .reconnecting:
                // A media-channel drop was detected; a bounded retry
                // (re-handshake with the EXISTING session key) is
                // scheduled (task RW-C-015). The windows stay, frozen
                // on their last frame.
                text = L10n.t("video.channel.reconnecting")
            case .idle, .active:
                if let channel = mediaReconnect.currentChannel {
                    switch channel.state {
                    case .idle, .handshaking:
                        text = L10n.t("video.channel.connecting")
                    case .open:
                        text = L10n.t("video.channel.open")
                    case .closed:
                        text = L10n.t("video.channel.closed")
                    }
                } else {
                    text = L10n.t("video.channel.closed")
                }
            }
        }
        mediaStatusLabel.stringValue =
            L10n.t("video.channel.label") + ": " + text
        // Menu-bar (tray) presence (task HI-BOX-MENUBAR-TRAY): the
        // media-channel open/close refines the status line
        // ("Streaming" vs "Paired") — this is the media-state change
        // point (the same cadence as the media label).
        refreshMenuBar()
    }

    // MARK: Window delegate

    /// The MAIN application window only: the video NSWindows are also
    /// this controller's delegates (close-button interception, task
    /// RW-C-008), but they are closed via `pipeline.remove` (a direct
    /// `NSWindow.close()` — which bypasses the delegate), and their
    /// close-button path is intercepted in `windowShouldClose` (returns
    /// false — no `windowWillClose`). This guard keeps a defensive
    /// `windowWillClose` on a video window from tearing down the
    /// signaling session.
    func windowWillClose(_ notification: Notification) {
        guard let win = notification.object as? NSWindow,
              win === window else { return }
        client.disconnect()
    }

    /// Focus loss: release tracked pressed-key state (FR-07/8.1 —
    /// "reset outstanding key state on focus loss or connection loss").
    func windowDidResignKey(_ notification: Notification) {
        shortcutsModel.service.reset()
    }

    /// Window resize — user drag OR host-driven re-track (task
    /// RW-C-011, FR-04 client). TWO effects, both main-thread:
    /// 1. STALE-FRAME SCALING: re-fit the LAST decoded frame to the
    ///    NEW content size (`redrawLastFrame` — the aspect-fit pure
    ///    transform, the same one fresh frames use). This is what keeps
    ///    a resize transition from showing a black flash or the
    ///    old-size frame stretched, while new host frames are still in
    ///    flight (between a synchronized resize and the
    ///    Host's re-announced geometry / new frames).
    /// 2. DEBOUNCE: note the new LOCAL size in the resize model —
    ///    NOTHING is sent. The Host is only resized by the explicit
    ///    commit (the "Resize Remote Window" affordance). The Host's
    ///    announced geometry stays the window's RESTING size: the next
    ///    host re-announce / `window_update` re-tracks the window to
    ///    the Host size (the existing RW-C-007 path).
    func windowDidResize(_ notification: Notification) {
        guard let win = notification.object as? NSWindow,
              let surface = surfaces.values.first(where: { $0.window === win })
        else { return } // the main app window: nothing to scale/note
        surface.redrawLastFrame()
        resizeModel.noteLocalResize(win.contentRect(forFrameRect: win.frame).size,
                                    for: surface.windowID)
    }

    // MARK: Full-screen lifecycle (task RW-C-011, FR-04 client)

    /// The NSWindow full-screen delegate notifications feed the
    /// per-window `WindowFullScreenState` machine (the toggle decision
    /// — the AppKit enter/exit is what triggered these) and keep the
    /// "Full Screen" / "Exit Full Screen" affordance in sync. Only the
    /// VIDEO windows reach these methods' effect: the main window is
    /// never a full-screen target — `targetVideoWindow` never returns
    /// it, and its `collectionBehavior` carries no `.fullScreenPrimary`
    /// (only the video surfaces set that — `VideoSurfaceView`). (P5 doc
    /// correction: the main window IS `.resizable` — `showMainWindow`
    /// creates it with `.resizable`; full-screen availability is
    /// governed by `collectionBehavior`, not the style mask.)
    private func fullScreenState(for window: NSWindow) -> WindowFullScreenState? {
        surfaces.values.first { $0.window === window }
            .flatMap { fullScreenState[$0.windowID] }
    }

    func windowWillEnterFullScreen(_ notification: Notification) {
        guard let win = notification.object as? NSWindow,
              let state = fullScreenState(for: win) else { return }
        // P5 (D1e) exit-restore contract, CAPTURE half: record the
        // window's CURRENT (pre-fullscreen) frame + style mask +
        // titlebar visibility — the window is still windowed here.
        // windowDidExitFullScreen re-asserts exactly this, so the exit
        // no longer depends 100% on AppKit's internal restore.
        state.savePreFullScreen(PreFullScreenSnapshot(
            frame: win.frame,
            styleMaskRawValue: win.styleMask.rawValue,
            titlebarVisible: win.styleMask.contains(.titled)))
        state.willEnterFullScreen()
        refreshVideoSizeUI()
    }

    func windowDidEnterFullScreen(_ notification: Notification) {
        guard let win = notification.object as? NSWindow,
              let state = fullScreenState(for: win) else { return }
        state.didEnterFullScreen()
        refreshVideoSizeUI()
    }

    func windowWillExitFullScreen(_ notification: Notification) {
        guard let win = notification.object as? NSWindow,
              let state = fullScreenState(for: win) else { return }
        state.willExitFullScreen()
        refreshVideoSizeUI()
    }

    func windowDidExitFullScreen(_ notification: Notification) {
        guard let win = notification.object as? NSWindow,
              let surface = surfaces.values.first(where: { $0.window === win }),
              let state = fullScreenState(for: win) else { return }
        state.didExitFullScreen()
        // P5 (D1e) exit-restore contract, ASSERT half: re-assert the
        // saved pre-fullscreen frame + style mask (titled chrome) so
        // the window returns to its normal titled, correctly-sized
        // form — DETERMINISTIC, whether or not AppKit's own restore
        // survived the transition. Style mask FIRST (restore the
        // chrome), then the frame rect (titlebar included).
        if let snapshot = state.takePreFullScreenRestore() {
            win.styleMask = NSWindow.StyleMask(rawValue: snapshot.styleMaskRawValue)
            win.setFrame(snapshot.frame, display: true)
        }
        // Reconcile the affordance from the converged (windowed) state,
        // then ONE clean re-render at the restored content size (P5
        // render hygiene — the surface must not show a stale/partial
        // transition frame).
        refreshVideoSizeUI()
        surface.redrawLastFrame()
    }

    // MARK: View helpers

    private func makeLabel(_ text: String, bold: Bool = false) -> NSTextField {
        let label = NSTextField(labelWithString: text)
        if bold {
            label.font = NSFont.boldSystemFont(ofSize: NSFont.systemFontSize + 2)
        }
        return label
    }

    private func makeButton(_ title: String, action: Selector) -> NSButton {
        let button = NSButton(title: title, target: self, action: action)
        button.translatesAutoresizingMaskIntoConstraints = false
        return button
    }
}
