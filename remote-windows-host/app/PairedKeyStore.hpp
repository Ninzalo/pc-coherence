#ifndef RWH_APP_PAIREDKEYSTORE_HPP
#define RWH_APP_PAIREDKEYSTORE_HPP

// RW-H-014 (H-FOUND): the host-side store of currently-paired session
// keys, shared between the signaling layer (SignalingSessionHandler)
// and the media channel (PROTOCOL §9.2 handshake verification + §9.3
// stream key derivation).
//
// Content policy (AGENTS.md rule 9 / PROTOCOL §9.7): the keys are
// derived from the one-time pairing code + host name and are secret
// material — they are NEVER logged. This store holds only in-memory
// refcounts; nothing here writes keys to disk or to a log.
//
// Refcount model: each live paired signaling session holds one
// reference to its session key (two clients paired with the same code
// share the key). acquire() fires on pairing, release() on
// disconnection (or re-pairing with a different code). A key with
// zero references is removed.

#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace remotewindows::app {

class PairedKeyStore {
 public:
  // Acquire one reference on a 64-char lowercase-hex session key.
  // `on_new_key` (if set) fires on the calling thread exactly when the
  // key transitions from 0 to 1 holders (the media server re-adds its
  // streams so the new key's media keys are derived).
  void acquire(const std::string& key_hex);
  // Release one reference; the key is removed at 0.
  void release(const std::string& key_hex);

  // Every key currently held by >= 1 live paired session.
  std::vector<std::string> activeKeys() const;
  // The most recently acquired key ("" when none). Used for §9.3
  // stream-key derivation (MVP single-active-key model: a stream
  // carries one media_key; a later pairing epoch re-adds the streams
  // with the new key).
  std::string latestKey() const;
  bool empty() const;
  size_t size() const;

  // Observer for 0->1 transitions (set before pairing traffic starts).
  void setOnNewKey(std::function<void(const std::string& key_hex)> cb);

 private:
  mutable std::mutex mu_;
  std::map<std::string, size_t> counts_;
  std::string latest_;
  std::function<void(const std::string&)> on_new_key_;
};

}  // namespace remotewindows::app

#endif  // RWH_APP_PAIREDKEYSTORE_HPP
