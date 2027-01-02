#pragma once

#include <chrono>
#include <map>
#include <optional>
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
  // try it is in has ended, at most Zenoh's open_timeout later. The principal is who asks, a
  // name in the Core's authority file. Without one it may read and stop.
  explicit Client(std::string principal = {}, std::string secret = {});
  [[nodiscard]] const std::string& principal() const { return principal_; }
  [[nodiscard]] const zenoh::Session& session() const { return session_; }
  template <class Request>
  [[nodiscard]] std::string sealed(const std::string& key, Request request) const {
    *request.mutable_header() = header(key);
    return with_proof(key, request.SerializeAsString());
  }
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
    v1::RequestHeader& header = *request.mutable_header();
    header = this->header(key);
    for (int tries = 0;;) {
      Reply reply;
      const std::string sent = with_proof(key, request.SerializeAsString());
      if (!reply.ParseFromString(ask(key, sent, timeout, hold_on))) {
        throw std::runtime_error("the answer on " + key + " is not a " + reply.GetTypeName());
      }
      learn(key, reply.header());
      const bool is_proven = reply.header().code() != v1::RESULT_CODE_UNPROVEN;
      if (is_proven || secret_.empty() || reply.header().challenge().empty() ||
          tries++ == kChallenges) {
        return reply;
      }
      header.set_challenge(reply.header().challenge());
    }
  }
  template <class Reply, class Request>
  [[nodiscard]] std::optional<Reply> call_once(const std::string& key, Request request,
                                               std::chrono::milliseconds timeout) const {
    const auto answers = get(key, sealed(key, std::move(request)), timeout);
    Reply reply;
    if (answers.empty() || !answers.front().ok || !reply.ParseFromString(answers.front().payload)) {
      return std::nullopt;
    }
    learn(key, reply.header());
    return reply;
  }
  // Every Core that answers, found by its identity. Asks again, up to the edit timeout, until one
  // does, or until the one `wanted` names does, by its name or ID: it may be slow to connect.
  [[nodiscard]] std::vector<v1::GetIdentityReply> cores(const std::string& wanted = {}) const;
  // What is published on a key, from now on. status/* of a Core is its summary and its events.
  [[nodiscard]] Feed subscribe(const std::string& key) const;

 private:
  static constexpr int kChallenges = 3;
  [[nodiscard]] v1::RequestHeader header(const std::string& key) const;
  void learn(const std::string& key, const v1::ReplyHeader& header) const;
  [[nodiscard]] std::string with_proof(const std::string& key, std::string request) const;
  [[nodiscard]] std::string ask(const std::string& key, const std::string& payload,
                                std::chrono::milliseconds timeout, bool hold_on) const;

  zenoh::Session session_;
  std::string principal_;
  std::string secret_;
  mutable std::map<std::string, std::string> challenges_;
};

}  // namespace poseidon::triton
