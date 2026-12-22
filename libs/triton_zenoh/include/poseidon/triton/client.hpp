#pragma once

#include <chrono>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <zenoh.hxx>

#include "poseidon/triton/v1/triton.pb.h"

namespace poseidon::triton {

// The timeout classes of the operations. A retry doubles them.
constexpr std::chrono::milliseconds kCommand{2000};  // execution/*
constexpr std::chrono::milliseconds kEdit{5000};     // catalog/*, library/*

// One answer to a query.
struct Answer {
  bool ok = false;      // false: the Core could not read the request, and `payload` says why
  std::string payload;  // the reply message, serialized
  std::string key;      // the key the answer was sent on: the operation's own, on one Core
  std::string encoding;
};

// The 36 characters of a UUID held as 16 bytes, as it is in a key.
std::string uuid_text(const std::string& bytes);
// The other way. Throws std::runtime_error for anything but a lowercase UUID.
std::string uuid_bytes(const std::string& text);
// The key every operation of that Core starts with: poseidon/<id>/v1/
std::string key_prefix(const v1::GetIdentityReply& core);

// What to tell an operator when no Core answers: where this client looks for one, by the file
// $ZENOH_CONFIG names, and where to read more. Throws std::runtime_error if that file is no
// configuration.
std::string no_core_answers();

// A client of the Triton API on Zenoh. Write operation keys out whole: a wildcard reaches every
// operation it matches, start and stop among them.
class Client {
 public:
  using Feed = zenoh::Subscriber<zenoh::channels::FifoHandler<zenoh::Sample>>;

  // Opens the Zenoh session, configured by the file $ZENOH_CONFIG names if it is set. Tries for
  // ten seconds, since the Core may still be starting, and then throws std::runtime_error once the
  // try it is in has ended, at most Zenoh's open_timeout later. The client ID is 16 bytes a caller
  // kept from an earlier Client, or new and random.
  explicit Client(std::string client_id = {});
  [[nodiscard]] const std::string& id() const { return id_; }
  [[nodiscard]] const zenoh::Session& session() const { return session_; }
  // The header of a new request from this client.
  [[nodiscard]] v1::RequestHeader header() const;
  // Every answer to one query, sent once. `everyone` asks every Core the key matches, not one.
  // NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a key, then what is sent on it
  [[nodiscard]] std::vector<Answer> get(const std::string& key, const std::string& payload,
                                        std::chrono::milliseconds timeout,
                                        bool everyone = false) const;
  // One request to one Core, on the operation's key. Sets the header. Without an answer it tries
  // three more times, same request ID, double the timeout. Throws std::runtime_error at the end.
  // With no link a try ends at once, and so do they all. `hold_on` keeps sending for as long as the
  // tries would take, so that a link that comes back still carries the request.
  template <class Reply, class Request>
  [[nodiscard]] Reply call(const std::string& key, Request request,
                           std::chrono::milliseconds timeout, bool hold_on = false) const {
    *request.mutable_header() = header();
    Reply reply;
    if (!reply.ParseFromString(ask(key, request.SerializeAsString(), timeout, hold_on))) {
      throw std::runtime_error("the answer on " + key + " is not a " + reply.GetTypeName());
    }
    return reply;
  }
  // Every Core that answers, found by its identity. Asks again, up to the edit timeout, until one
  // does, or until the one `wanted` names does, by its name or ID: it may be slow to connect.
  [[nodiscard]] std::vector<v1::GetIdentityReply> cores(const std::string& wanted = {}) const;
  // What is published on a key, from now on. status/* of a Core is its summary and its events.
  [[nodiscard]] Feed subscribe(const std::string& key) const;

 private:
  [[nodiscard]] std::string ask(const std::string& key, const std::string& payload,
                                std::chrono::milliseconds timeout, bool hold_on) const;

  zenoh::Session session_;
  std::string id_;
};

}  // namespace poseidon::triton
