//
//  MediaReconnect.swift
//  RemoteWindowsCore
//
//  PROTOCOL §9.2/§9.6 + plan Stage 10 (T13-client / task RW-C-015):
//  media-channel AUTO-RECONNECT — the CLIENT half of the Host's merged
//  RW-H-023 behavior.
//
//  When the media channel (TCP 47988) DROPS mid-session — a socket
//  close, a §9.6 GCM-tag/framing failure, a handshake reject — the
//  SIGNALING session (47987) is architecturally separate and the
//  client STAYS PAIRED. Today (pre-RW-C-015) the AppController just
//  labeled the channel "Closed" and waited for a full re-pairing; this
//  controller closes that gap: it re-establishes the media channel on
//  the client's own,
//
//    * DETECT   — a channel created here reports onClosed(reason != nil)
//                 (every §9.6 typed close + socket close funnels through
//                 it; FR-13: malformed input never crashes, it closes).
//    * RE-ESTABLISH — a FRESH `MediaChannel` (a fresh `MediaStreamState`
//                 built by the owner's `makeChannel`) + a re-run of the
//                 §9.2 handshake (16-byte host nonce → 32-byte
//                 HMAC-SHA256 reply) using the EXISTING session key
//                 derived once on pairing — NO re-pairing, no
//                 re-entering the code, the signaling connection stays
//                 up and unauthenticated re-connections are still
//                 rejected by the Host.
//    * RESET    — the fresh `MediaStreamState` restarts EVERY per-window
//                 GCM packet_counter at 0, which MUST match the Host's
//                 per-Conn counter reset on the re-connection (RW-H-023)
//                 or the GCM tags fail; the owner re-registers each
//                 known window (the Host does NOT re-announce) and
//                 re-registers the decode pipeline (a fresh VideoToolbox
//                 session per window, ready for the re-connection's
//                 keyframe per the §9.5 anchor — no mid-GOP resume).
//    * BOUNDED + HONEST — a retry with exponential backoff (1s, 2s, 4s,
//                 8s, 8s), at most `maxAttempts` (5) reconnect attempts
//                 per drop incident; then the HONEST `.mediaLost` state
//                 (L10n) — the user re-pairs (Disconnect + Connect).
//                 NEVER an infinite reconnect loop.
//    * ONE CONNECTION — the controller owns at most ONE MediaChannel at
//                 a time; each retry is created only AFTER the previous
//                 channel's close is delivered, so the client never
//                 holds two media connections. The Host's
//                 one-media-connection-per-session supersession
//                 (RW-H-023) then makes the new connection active and
//                 cleanly retires any stale duplicate the Host still
//                 saw (no double-push).
//
//  Main-thread-only (the AppController hops every callback to the main
//  queue before calling in), like the rest of the session wiring.
//  AppKit-free + deterministic: scheduling goes through
//  `MediaReconnectScheduler`, which the tests replace with a manual
//  scheduler (no real timers in the model-level tests).
//
//  Content policy (MediaHandshake.swift): the session key, nonces, and
//  frame payloads are NEVER logged; only stream IDs, frame sequence
//  numbers, durations, and error counts may be surfaced. This type
//  logs/records none of the forbidden material.

import Foundation

// MARK: - Constants

/// Bounded retry policy for the media auto-reconnect (task RW-C-015).
public enum MediaReconnectConstants {
    /// Maximum number of RECONNECT attempts per drop incident (the
    /// first connection made at pairing is not counted as an attempt).
    /// After the `maxAttempts`-th reconnect attempt fails, the
    /// controller transitions to the HONEST `.mediaLost` state — never
    /// an infinite loop.
    public static let maxAttempts = 5
    /// Backoff base: attempt N waits `baseDelayMs * 2^(N-1)`, capped at
    /// `maxDelayMs` → 1s, 2s, 4s, 8s, 8s for attempts 1...5 (23s total).
    public static let baseDelayMs: Int64 = 1_000
    public static let maxDelayMs: Int64 = 8_000

    /// Backoff for reconnect attempt N (1-based), capped.
    public static func backoffMs(attempt: Int) -> Int64 {
        let exponent = Swift.min(Swift.max(attempt - 1, 0), 30)
        let delay = baseDelayMs * (Int64(1) << exponent)
        return Swift.min(delay, maxDelayMs)
    }
}

// MARK: - Scheduler seam

/// One scheduled unit of work (cancelable) — the reconnect backoff's
/// scheduling seam's handle (`Comparable` by `id`: scheduling order).
public struct MediaReconnectToken: Hashable, Comparable {
    public let id: UInt64
    public static func < (lhs: MediaReconnectToken,
                          rhs: MediaReconnectToken) -> Bool {
        lhs.id < rhs.id
    }
}

/// Scheduling seam for the reconnect backoff (the tests replace this
/// with a manual scheduler — no real timers in the model-level tests;
/// the production implementation is one-shot timers on the main
/// queue).
public protocol MediaReconnectScheduler: AnyObject {
    /// Schedule `action` to run once, `afterMs` milliseconds from now.
    func schedule(afterMs: Int64, _ action: @escaping () -> Void) -> MediaReconnectToken

    /// Cancel a pending token (no-op if already fired).
    func cancel(_ token: MediaReconnectToken)
}

/// Production scheduler: one-shot timers on the main dispatch queue
/// (the controller is main-thread-only; `action` runs on the main
/// queue).
public final class MainQueueReconnectScheduler: MediaReconnectScheduler {
    private let lock = NSLock()
    private var nextID: UInt64 = 0
    private var pending: [UInt64: DispatchWorkItem] = [:]

    public init() {}

    public func schedule(afterMs: Int64, _ action: @escaping () -> Void) -> MediaReconnectToken {
        let work = DispatchWorkItem(block: action)
        lock.lock()
        nextID &+= 1
        let token = MediaReconnectToken(id: nextID)
        pending[token.id] = work
        lock.unlock()
        DispatchQueue.main.asyncAfter(deadline: .now() + .milliseconds(Int(afterMs)),
                                      execute: work)
        return token
    }

    public func cancel(_ token: MediaReconnectToken) {
        lock.lock()
        let work = pending.removeValue(forKey: token.id)
        lock.unlock()
        work?.cancel()
    }
}

// MARK: - Controller

/// The bounded media-channel auto-reconnect state machine (task
/// RW-C-015). See the file header for the contract. The owner
/// (AppController) supplies:
///
/// * `isPaired` — the signaling session is PAIRED (media only exists
///   for a paired session; no retries when it is not).
/// * `makeChannel` — build a FRESH `MediaChannel` + FRESH
///   `MediaStreamState` (per-window packet_counters restarting at 0)
///   with the known windows re-registered; `nil` when the session key
///   is unavailable (honest `.mediaLost` — nothing to (re)handshake
///   with). The controller connects the returned channel; the owner
///   must wire the channel's `onOpen`/`onClosed` back into
///   `noteChannelOpen`/`noteChannelClosed`.
public final class MediaReconnectController {
    /// Controller state (honest + surfaceable via L10n).
    public enum State: Equatable {
        /// No session in flight (unpaired, or after `stop()`).
        case idle
        /// A channel is connecting/open; frames may flow.
        case active
        /// The current channel dropped; attempt `attempt` (1-based) is
        /// scheduled at the backoff delay.
        case reconnecting(attempt: Int)
        /// BOUNDED retries exhausted: the HONEST terminal state — the
        /// owner surfaces "media lost" (the user re-pairs). No further
        /// attempts until `start()` (a fresh pairing).
        case mediaLost
    }

    public private(set) var state: State = .idle
    /// Reconnect attempts consumed in the current incident (0 after a
    /// healthy open, `start()`, or `stop()`).
    public private(set) var attemptsUsed: Int = 0
    /// The channel the controller is currently driving (nil between
    /// close and the scheduled retry; the owner's stale-channel guard
    /// compares against this).
    public private(set) var currentChannel: MediaChannel?
    /// State-change hook (the owner refreshes the media label).
    public var onStateChange: ((State) -> Void)?

    private let maxAttempts: Int
    private let isPaired: () -> Bool
    private let makeChannel: () -> MediaChannel?
    private let scheduler: MediaReconnectScheduler
    private var pendingToken: MediaReconnectToken?

    public init(maxAttempts: Int = MediaReconnectConstants.maxAttempts,
                isPaired: @escaping () -> Bool,
                makeChannel: @escaping () -> MediaChannel?,
                scheduler: MediaReconnectScheduler) {
        precondition(maxAttempts >= 1)
        self.maxAttempts = maxAttempts
        self.isPaired = isPaired
        self.makeChannel = makeChannel
        self.scheduler = scheduler
    }

    /// The signaling session is PAIRED (pairing just completed, or a
    /// fresh pairing after a media-lost state): reset the attempt
    /// budget and open the FIRST channel (it does the §9.2 handshake
    /// with the session key derived on pairing).
    public func start() {
        cancelPending()
        attemptsUsed = 0
        currentChannel = nil
        guard let channel = makeChannel() else {
            // No session key (defensive: the key is always present
            // while paired, but never crash — FR-13): honest terminal.
            setState(.mediaLost)
            return
        }
        currentChannel = channel
        setState(.active)
        channel.connect()
    }

    /// The channel this controller created was ACCEPTED (§9.2
    /// handshake OK): the drop incident is over — the attempt budget
    /// restarts (a later drop gets the full bounded budget again).
    public func noteChannelOpen(channel: MediaChannel) {
        guard channel === currentChannel else { return }
        attemptsUsed = 0
    }

    /// The channel this controller created reported a close.
    /// - `nil` reason: self-initiated close (`stop()` already ran the
    ///   reset) — ignored.
    /// - §9.6 reason: a media-channel failure. The session may still
    ///   be PAIRED (the signaling connection is separate) → schedule
    ///   the next bounded reconnect attempt; the budget exhausted or
    ///   the session gone → the honest terminal state.
    public func noteChannelClosed(channel: MediaChannel,
                                  reason: MediaChannel.ClosedReason?) {
        // Stale guard: only the channel we are driving (or just
        // stopped) is ours to act on — never two channels in flight.
        guard channel === currentChannel else { return }
        currentChannel = nil
        guard reason != nil else { return }
        guard isPaired() else {
            // The session went away underneath the media channel: the
            // signaling teardown owns the UI (no retry without a key).
            attemptsUsed = 0
            setState(.idle)
            return
        }
        guard attemptsUsed < maxAttempts else {
            // BOUNDED: the honest terminal state (NOT an infinite
            // loop). The owner surfaces "media lost — re-pair".
            setState(.mediaLost)
            return
        }
        attemptsUsed += 1
        setState(.reconnecting(attempt: attemptsUsed))
        let delay = MediaReconnectConstants.backoffMs(attempt: attemptsUsed)
        pendingToken = scheduler.schedule(afterMs: delay) { [weak self] in
            self?.beginReconnectAttempt()
        }
    }

    /// Session teardown (signaling disconnect/reject/lock, or the
    /// user's Disconnect): cancel any pending retry, self-close the
    /// current channel (it reports onClosed(nil), which the stale
    /// guard drops), reset to `.idle`.
    public func stop() {
        cancelPending()
        let channel = currentChannel
        currentChannel = nil
        attemptsUsed = 0
        setState(.idle)
        channel?.close()
    }

    // MARK: Private

    private func beginReconnectAttempt() {
        pendingToken = nil
        // A newer incident may have replaced this one (stop()/start()
        // raced the timer): only act on the attempt we scheduled.
        guard case .reconnecting(let attempt) = state, attempt == attemptsUsed
        else { return }
        guard isPaired() else {
            setState(.idle)
            return
        }
        guard let channel = makeChannel() else {
            setState(.mediaLost)
            return
        }
        // The previous channel's close was already delivered (that is
        // what scheduled this attempt): at most ONE channel at a time —
        // the Host's supersession (RW-H-023) retires any stale
        // duplicate server-side; the client never holds two.
        currentChannel = channel
        setState(.active)
        channel.connect()
    }

    private func cancelPending() {
        if let token = pendingToken {
            scheduler.cancel(token)
            pendingToken = nil
        }
    }

    private func setState(_ new: State) {
        state = new
        onStateChange?(new)
    }
}
