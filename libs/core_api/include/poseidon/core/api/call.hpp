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

// How Zenoh names what a payload is.
inline zenoh::Encoding encoding(const google::protobuf::Message& message) {
  return zenoh::Encoding{"application/protobuf;" + message.GetTypeName()};
}

// One request to one operation, from its query to its reply. A reply that cannot be sent, as its
// client has gone, is no error of the Core's. Once `fits` or `read` returns false, the client has
// its answer.
template <class Request, class Reply>
struct Call {
  Call(zenoh::Query asked, std::string its_key)
      : query{std::move(asked)}, key{std::move(its_key)} {}
  // What triton.proto says of the operation: its key and what it may take.
  static const msg::Operation& label() {
    return Request::descriptor()->options().GetExtension(msg::operation);
  }
  // Of all the client sent, whether the Core reads it or not: the query holds it until its end.
  [[nodiscard]] std::size_t bytes() const {
    const auto payload = query.get_payload();
    const auto attachment = query.get_attachment();
    return (payload ? payload->get().size() : 0) + (attachment ? attachment->get().size() : 0) +
           query.get_parameters().size();
  }
  // Whether it is no more than the operation takes. If not, says so to the client: nothing larger
  // is read.
  bool fits() {
    if (bytes() <= label().request_max()) {
      return true;
    }
    refuse(msg::RESULT_CODE_INVALID_ARGUMENT,
           std::format("the request is {} bytes, and {} takes at most {}", bytes(), label().key(),
                       label().request_max()));
    return false;
  }
  // Who asks, or nobody if the payload does not begin with a header. Reads no more than that.
  [[nodiscard]] std::string principal() const {
    static_assert(Request::kHeaderFieldNumber == 1);
    const auto payload = query.get_payload();
    if (!payload) {
      return {};
    }
    std::array<std::uint8_t, kHeaderMax> start{};
    zenoh::Bytes::Reader reader = payload->get().reader();
    return sender_in(std::span{start}.first(reader.read(start.data(), start.size())));
  }
  // Reads the payload into `request`. False, and an error is sent, if it is no such message.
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
  // For a stop, which nothing in its payload may prevent: one that is too large or no such message
  // counts as empty.
  void read_or_clear() {
    if (bytes() > label().request_max() || !parse()) {
      request.Clear();
    }
  }
  void send() const {
    zenoh::Query::ReplyOptions options;
    options.encoding = encoding(reply);
    zenoh::ZResult gone = 0;
    query.reply(zenoh::KeyExpr{key}, reply.SerializeAsString(), std::move(options), &gone);
  }
  void refuse(msg::ResultCode code, const std::string& why) {
    api::refuse(*reply.mutable_header(), code, why);
    send();
  }

  bool parse() {
    const auto payload = query.get_payload();
    return request.ParseFromString(payload ? payload->get().as_string() : std::string{});
  }

  zenoh::Query query;
  // The operation's own. The reply goes on it, so that a query with a wildcard, which several Cores
  // and several operations answer, gets every answer under its own name.
  std::string key;
  Request request;  // what a handler reads
  Reply reply;      // and what it fills in
};

}  // namespace poseidon::api
