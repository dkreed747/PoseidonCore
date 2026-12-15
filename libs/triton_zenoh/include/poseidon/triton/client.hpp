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
// The key every operation of that Core starts with: poseidon/<id>/v1/
std::string key_prefix(const v1::GetIdentityReply& core);

// A client of the Triton API on Zenoh. Operation keys are written out whole: a key with a
// wildcard reaches every operation it matches, start and stop among them.
class Client {
 public:
  using Feed = zenoh::Subscriber<zenoh::channels::FifoHandler<zenoh::Sample>>;

  // Opens the Zenoh session, with the configuration file $ZENOH_CONFIG names if it is set. Keeps
  // trying for ten seconds, since the Core it connects to may still be starting, then throws
  // std::runtime_error.
  Client();

  // The header of a new request from this client.
  [[nodiscard]] v1::RequestHeader header() const;
  // Every answer to one query, sent once. `everyone` asks every Core the key matches, not one.
  // NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a key, then what is sent on it
  [[nodiscard]] std::vector<Answer> get(const std::string& key, const std::string& payload,
                                        std::chrono::milliseconds timeout,
                                        bool everyone = false) const;
  // One request to one Core, on the operation's key. Sets the header. Without an answer it tries
  // three more times with the same request ID, the timeout doubled each time. Throws
  // std::runtime_error when no Core answers, or the answer is not a Reply.
  template <class Reply, class Request>
  [[nodiscard]] Reply call(const std::string& key, Request request,
                           std::chrono::milliseconds timeout) const {
    *request.mutable_header() = header();
    Reply reply;
    if (!reply.ParseFromString(ask(key, request.SerializeAsString(), timeout))) {
      throw std::runtime_error("the answer on " + key + " is not a " + reply.GetTypeName());
    }
    return reply;
  }
  // Every Core that answers, found by its identity. Waits up to the edit timeout for the first.
  [[nodiscard]] std::vector<v1::GetIdentityReply> cores() const;
  // What is published on a key, from now on. status/* of a Core is its summary and its events.
  [[nodiscard]] Feed subscribe(const std::string& key) const;

 private:
  [[nodiscard]] std::string ask(const std::string& key, const std::string& payload,
                                std::chrono::milliseconds timeout) const;

  zenoh::Session session_;
  std::string id_;  // the client ID: 16 random bytes, new with every Client
};

}  // namespace poseidon::triton
