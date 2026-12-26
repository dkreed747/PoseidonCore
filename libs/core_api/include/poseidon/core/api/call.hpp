#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>
#include <string>
#include <utility>
#include <zenoh.hxx>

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
  [[nodiscard]] std::string payload() const {
    const auto sent = query.get_payload();
    return sent ? sent->get().as_string() : std::string{};
  }
  [[nodiscard]] msg::RequestHeader first_header() const {
    static_assert(Request::kHeaderFieldNumber == 1);
    const auto payload = query.get_payload();
    if (!payload) {
      return {};
    }
    std::array<std::uint8_t, kHeaderMax> start{};
    zenoh::Bytes::Reader reader = payload->get().reader();
    return header_in(std::span{start}.first(reader.read(start.data(), start.size())));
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
    if (bytes() > label().request_max() || !parse()) {
      request.Clear();
    }
  }
  void send() const {
    zenoh::Query::ReplyOptions options;
    options.encoding = encoding(reply);
    zenoh::ZResult gone = 0;
    query.reply(zenoh::KeyExpr{key}, bytes_within_limit(reply, label()), std::move(options), &gone);
  }
  void refuse(msg::ResultCode code, const std::string& why) {
    api::refuse(*reply.mutable_header(), code, why);
    send();
  }

  bool parse() { return request.ParseFromString(payload()); }

  zenoh::Query query;
  std::string key;
  Request request;
  Reply reply;
};

}  // namespace poseidon::api
