
#ifndef RWH_NETWORK_SIGNALING_SERVER_HPP
#define RWH_NETWORK_SIGNALING_SERVER_HPP

// Host-side LAN signaling server (FR-10). Per-connection worker threads;
// malformed frames are counted and dropped (no crash, PROTOCOL §3/§8).

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/protocol_types.hpp"
#include "network/tcp_socket.hpp"

namespace remotewindows::net {

class Connection;

class SignalingServer {
 public:
  struct Handler {
    virtual ~Handler() = default;
    // Return false to close the connection.
    virtual bool onEnvelope(Connection& c,
                            const remotewindows::protocol::Envelope& e) = 0;
    virtual void onConnection(Connection& c) {}
    virtual void onDisconnection(Connection& c) {}
  };

  explicit SignalingServer(Handler* handler);
  ~SignalingServer();

  // The handler must outlive the server (or outlive the last stop()):
  // worker threads call back into it until stop() returns.
  bool start(const std::string& addr, uint16_t port, std::string& err);
  // RW-H-022 (H-NET/H-SEC): optional LAN source-IP admission predicate,
  // consulted in the accept loop BEFORE a per-connection worker is spawned.
  // A peer whose IP the predicate rejects has its accepted socket closed
  // immediately (counted in ipRejects(); no worker, no DoS). Must be set
  // BEFORE start() (the accept thread reads it). A null predicate (the
  // default) accepts every peer — byte-identical to pre-RW-H-022.
  void setSourceIpAdmission(std::function<bool(const std::string&)> fn) {
    admission_ = std::move(fn);
  }
  uint16_t port(std::string& err);
  // Stops the listener, closes all connections and JOINS every
  // per-connection worker thread. When stop() returns, no worker can
  // still touch this server or the handler (the previous detached-thread
  // design let workers outlive stop()/destruction and crash on the freed
  // handler; RW-H-013).
  void stop();
  bool isRunning() const;
  size_t connectionCount() const;
  uint64_t malformedFrames() const;
  uint64_t envelopesReceived() const;
  // RW-H-022: number of accepted connections rejected at accept time by
  // the source-IP admission predicate (counters only, secret-free).
  uint64_t ipRejects() const;
  // RW-H-017 (host->client push channel): a snapshot of the currently
  // live connections. Callers get COPIES of the shared_ptr, so each
  // Connection stays alive for the duration of the caller's iteration
  // even if a per-connection worker concurrently closes and
  // deregisters it. Sending to a closing socket simply fails (isOpen()
  // / sendAll() report it); the caller must tolerate that.
  std::vector<std::shared_ptr<Connection>> liveConnections() const;

 private:
  void acceptLoop();
  void connectionLoop(std::shared_ptr<Connection> conn);

  Handler* handler_;
  std::atomic<bool> running_{false};
  std::thread accept_thread_;
  TcpSocket listener_;
  mutable std::mutex conns_mutex_;
  std::vector<std::shared_ptr<Connection>> conns_;
  // Per-connection worker threads, tracked (never detached). A worker
  // may exit before stop() without removing its handle: stop() joins
  // every entry (joining an already-finished thread returns immediately)
  // and leaves the list empty, so it cannot grow unbounded between
  // start()/stop() cycles.
  std::vector<std::thread> workers_;
  std::atomic<uint64_t> malformed_{0};
  std::atomic<uint64_t> envelopes_{0};
  // RW-H-022: source-IP admission (null = accept all, pre-RW-H-022).
  std::function<bool(const std::string&)> admission_;
  std::atomic<uint64_t> ip_rejects_{0};
};

class Connection {
 public:
  Connection(TcpSocket socket, SignalingServer* server)
      : socket_(std::move(socket)), server_(server) {}
  bool sendEnvelope(const remotewindows::protocol::Envelope& e,
                    std::string& err);
  std::string peerName() const { return socket_.peerName(); }
  // RW-H-022: the peer IP only (no port) — the session handler records the
  // paired client's IP into the shared source-IP policy.
  std::string peerIp() const { return socket_.peerIp(); }
  SignalingServer* server() const { return server_; }
  bool isOpen() const { return socket_.isOpen(); }

 private:
  friend class SignalingServer;
  TcpSocket socket_;
  SignalingServer* server_;
  // RW-H-017 (host->client push channel): the app layer may now send
  // envelopes on a connection from the registry-notification thread
  // (window_announce / window_remove) while the per-connection worker
  // thread concurrently sends replies on the SAME socket. Without
  // serialization the two sendAll() calls interleave and corrupt the
  // length-prefixed framing. This mutex makes every sendEnvelope()
  // frame-atomic regardless of the calling thread.
  std::mutex send_mutex_;
};

}  // namespace remotewindows::net

#endif
