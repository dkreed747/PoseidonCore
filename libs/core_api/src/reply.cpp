#include "poseidon/core/api/reply.hpp"

#include <google/protobuf/io/coded_stream.h>

#include <algorithm>
#include <cstdint>
#include <format>
#include <memory>
#include <string_view>
#include <utility>

namespace poseidon::api {
namespace {
constexpr std::size_t kLeastMessage = 128;

msg::ReplyHeader& header_of(google::protobuf::Message& reply) {
  const auto* field = reply.GetDescriptor()->FindFieldByNumber(1);
  return dynamic_cast<msg::ReplyHeader&>(*reply.GetReflection()->MutableMessage(&reply, field));
}

std::string shortened(std::string_view text, std::size_t most) {
  constexpr std::size_t kLastLine = 48;
  std::size_t end = most - kLastLine;
  if (const std::size_t line = text.rfind('\n', end - 1); line != std::string_view::npos) {
    end = line + 1;
  } else {
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U) {
      --end;
    }
  }
  const std::string_view kept = text.substr(0, end);
  const std::string_view rest = text.substr(end);
  if (!kept.ends_with('\n')) {
    return std::format("{}... and {} more bytes\n", kept, rest.size());
  }
  const auto lines = std::ranges::count(rest, '\n') + (rest.ends_with('\n') ? 0 : 1);
  return std::format("{}and {} more\n", kept, lines);
}
}  // namespace

bool is_utf8(const std::string& text) {
  msg::ReplyHeader header;
  header.set_message(text);
  return header.ParseFromString(header.SerializeAsString());
}

std::string as_utf8(std::string text) {
  if (!is_utf8(text)) {
    std::ranges::replace_if(text, [](unsigned char byte) { return byte >= 0x80; }, '?');
  }
  return text;
}

std::string bytes_within_limit(const google::protobuf::Message& reply,
                               const msg::Operation& operation) {
  const std::size_t size = reply.ByteSizeLong();
  const std::size_t most = operation.reply_max();
  if (size <= most) {
    return reply.SerializeAsString();
  }
  const auto* field = reply.GetDescriptor()->FindFieldByNumber(1);
  const auto& header =
      dynamic_cast<const msg::ReplyHeader&>(reply.GetReflection()->GetMessage(reply, field));
  const std::unique_ptr<google::protobuf::Message> small{reply.New()};
  if (header.code() == msg::RESULT_CODE_OK) {
    refuse(
        header_of(*small), msg::RESULT_CODE_UNSUPPORTED,
        std::format("the reply is {} bytes, and {} sends at most {}", size, operation.key(), most));
    return small->SerializeAsString();
  }
  std::size_t rest = size - header.message().size();
  if (rest + kLeastMessage > most) {
    header_of(*small) = header;
    rest = small->ByteSizeLong() - header.message().size();
  } else {
    small->CopyFrom(reply);
  }
  msg::ReplyHeader& refusal = header_of(*small);
  if (rest + refusal.message().size() > most) {
    refusal.set_message(shortened(refusal.message(), most - rest));
  }
  return small->SerializeAsString();
}

std::string sender_in(std::span<const std::uint8_t> start) {
  constexpr std::uint32_t kHeader = 1U << 3U | 2U;
  google::protobuf::io::CodedInputStream wire{start.data(), static_cast<int>(start.size())};
  std::uint32_t size = 0;
  std::string bytes;
  msg::RequestHeader header;
  const bool whole = wire.ReadTag() == kHeader && wire.ReadVarint32(&size) &&
                     size <= start.size() && wire.ReadString(&bytes, static_cast<int>(size)) &&
                     header.ParseFromString(bytes);
  return whole ? header.principal() : std::string{};
}

}  // namespace poseidon::api
