#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <utility>
#include <vector>
#include <zenoh.hxx>

#include "poseidon/core/api/proofs.hpp"
#include "poseidon/core/api/reply.hpp"
#include "poseidon/triton/v1/triton.pb.h"

namespace poseidon::api {

inline zenoh::Encoding encoding(const google::protobuf::Message& message) {
  return zenoh::Encoding{"application/protobuf;" + message.GetTypeName()};
}

template <class Request, class Reply>
struct Call {
  Call(zenoh::Query asked, std::string its_key)
      : query{std::move(asked)}, key{std::move(its_key)} {}
  static const msg::Operation& label() {
    return Request::descriptor()->options().GetExtension(msg::operation);
  }
  [[nodiscard]] std::size_t bytes() const {
    const auto payload = query.get_payload();
    const auto attachment = query.get_attachment();
    return (payload ? payload->get().size() : 0) + (attachment ? attachment->get().size() : 0) +
           query.get_parameters().size();
  }
  bool fits() {
    if (bytes() <= label().request_max()) {
      return true;
    }
    refuse(msg::RESULT_CODE_INVALID_ARGUMENT,
           std::format("the request is {} bytes, and {} takes at most {}", bytes(), label().key(),
                       label().request_max()));
    return false;
  }
  void check(Proofs& proofs) {
    static_assert(Request::kHeaderFieldNumber == 1);
    const auto sent = query.get_payload();
    if (!sent || bytes() > label().request_max()) {
      return;
    }
    payload = sent->get().as_string();
    const std::vector<std::uint8_t> start{payload.begin(),
                                          payload.begin() + std::min(payload.size(), kHeaderMax)};
    verdict = proofs.check(key, header_in(start), payload, std::chrono::steady_clock::now());
  }
  bool read() {
    if (parse()) {
      return true;
    }
    zenoh::Query::ReplyErrOptions plain;
    plain.encoding = zenoh::Encoding{"text/plain"};
    zenoh::ZResult gone = 0;
    query.reply_err("the payload is not a " + request.GetTypeName(), std::move(plain), &gone);
    return false;
  }
  void read_or_clear() {
    if (!parse()) {
      request.Clear();
    }
  }
  void send() {
    if (!verdict.next_challenge.empty()) {
      reply.mutable_header()->set_challenge(verdict.next_challenge);
    }
    zenoh::Query::ReplyOptions options;
    options.encoding = encoding(reply);
    zenoh::ZResult gone = 0;
    query.reply(zenoh::KeyExpr{key}, bytes_within_limit(reply, label()), std::move(options), &gone);
  }
  void refuse(msg::ResultCode code, const std::string& why) {
    api::refuse(*reply.mutable_header(), code, why);
    send();
  }

  bool parse() { return request.ParseFromString(payload); }

  zenoh::Query query;
  std::string key;
  std::string payload;
  Verdict verdict;
  Request request;
  Reply reply;
};

}  // namespace poseidon::api
