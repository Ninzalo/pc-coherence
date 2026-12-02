
#include "network/signaling_server.hpp"

#include "core/protocol_json.hpp"
#include "core/protocol_validation.hpp"
#include "network/framing.hpp"

namespace remotewindows::net {

namespace {
constexpr int kMaxConsecutiveMalformed = 10;
}  // namespace

bool Connection::sendEnvelope(const remotewindows::protocol::Envelope& e,
                              std::string& err) {
  // RW-H-017: frame-atomic even when a push (host->client window
  // lifecycle envelopes) and this worker's reply interleave on the
  // same socket (see the send_mutex_ note in signaling_server.hpp).
  std::lock_guard<std::mutex> lk(send_mutex_);
  std::string json;
  if (!remotewindows::protocol::encodeEnvelopeSafe(e, json)) {
    err = "encode_failed";
    return false;
  }
  auto frame = encodeFrame(json);
  return socket_.sendAll(frame.data(), frame.size(), err);
}

SignalingServer::SignalingServer(Handler* handler) : handler_(handler) {}

SignalingServer::~SignalingServer() { stop(); }

bool SignalingServer::start(const std::string& addr, uint16_t port,
                            std::string& err) {
  if (running_.exchange(true)) return true;
  if (!listener_.bindAndListen(addr, port, err)) return false;
  accept_thread_ = std::thread([this] { acceptLoop(); });
  return true;
}

uint16_t SignalingServer::port(std::string& err) {
  return listener_.localPort(err);
}

void SignalingServer::stop() {
  if (!running_.exchange(false)) return;
  if (listener_.isOpen()) {
    // Unblock accept(): connect a throwaway socket to the listener.
    TcpSocket poke;
    std::string err;
    uint16_t p = listener_.localPort(err);
    if (p != 0) poke.connectTo("127.0.0.1", p, err);
    poke.close();
  }
  if (accept_thread_.joinable()) accept_thread_.join();
  std::vector<std::shared_ptr<Connection>> snapshot;
  std::vector<std::thread> workers;
  {
    std::lock_guard<std::mutex> lk(conns_mutex_);
    snapshot = conns_;
    conns_.clear();
    workers = std::move(workers_);
  }
  // Close the connection sockets first so any worker blocked in recv()
  // wakes up immediately, then join every per-connection worker (the
  // poke connection above spawns one as well). After this point no
  // worker can touch this server or the handler — safe to destroy.
  for (auto& c : snapshot) c->socket_.close();
  for (auto& t : workers)
    if (t.joinable()) t.join();
}

bool SignalingServer::isRunning() const { return running_; }

size_t SignalingServer::connectionCount() const {
  std::lock_guard<std::mutex> lk(conns_mutex_);
  return conns_.size();
}

uint64_t SignalingServer::malformedFrames() const { return malformed_; }
uint64_t SignalingServer::envelopesReceived() const { return envelopes_; }
uint64_t SignalingServer::ipRejects() const { return ip_rejects_; }

std::vector<std::shared_ptr<Connection>>
SignalingServer::liveConnections() const {
  std::lock_guard<std::mutex> lk(conns_mutex_);
  return conns_;  // copies of the shared_ptr keep each Connection alive
}

void SignalingServer::acceptLoop() {
  while (running_) {
    std::string err;
    auto sock = listener_.accept(err);
    if (!sock) {
      if (!running_) break;
      continue;
    }
    // RW-H-022: LAN source-IP admission (Option C), consulted BEFORE a
    // worker is spawned. A rejected peer's accepted socket is closed
    // immediately (bounded: no worker, no handshake, no DoS). Default
    // (null predicate) accepts every peer.
    if (admission_ && !admission_(sock->peerIp())) {
      std::lock_guard<std::mutex> lk(conns_mutex_);
      ip_rejects_++;
      sock->close();
      continue;
    }
    auto conn = std::make_shared<Connection>(std::move(*sock), this);
    // Tracked (not detached): stop() joins all workers, so none can
    // outlive the server object or its handler (RW-H-013).
    auto worker = std::thread([this, conn] { connectionLoop(conn); });
    {
      std::lock_guard<std::mutex> lk(conns_mutex_);
      conns_.push_back(conn);
      workers_.push_back(std::move(worker));
    }
    if (handler_) handler_->onConnection(*conn);
  }
}

void SignalingServer::connectionLoop(std::shared_ptr<Connection> conn) {
  int consecutive_malformed = 0;
  while (running_ && conn->isOpen()) {
    std::string json, err;
    if (!readFrame(conn->socket_, json, err)) {
      break;
    }
    remotewindows::protocol::Envelope env;
    std::string code;
    if (!remotewindows::protocol::decodeEnvelope(json, env, code)) {
      ++malformed_;
      if (++consecutive_malformed >= kMaxConsecutiveMalformed) break;
      continue;
    }
    consecutive_malformed = 0;
    if (!remotewindows::protocol::validate(env).ok) {
      ++malformed_;
      continue;
    }
    ++envelopes_;
    if (handler_ && !handler_->onEnvelope(*conn, env)) break;
  }
  conn->socket_.close();
  if (handler_) handler_->onDisconnection(*conn);
  {
    std::lock_guard<std::mutex> lk(conns_mutex_);
    for (auto it = conns_.begin(); it != conns_.end(); ++it)
      if (*it == conn) {
        conns_.erase(it);
        break;
      }
    // NOTE: this worker does NOT erase its own handle from workers_: a
    // joinable std::thread handle may only be destroyed after join()
    // (destroying it live calls std::terminate). stop() owns the join
    // and clears the list; exited-but-unjoined handles are reaped there
    // (joining an already-finished thread returns immediately).
  }
}

}  // namespace remotewindows::net
