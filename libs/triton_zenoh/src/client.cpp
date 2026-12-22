#include "poseidon/triton/client.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <format>
#include <memory>
#include <random>
#include <thread>
#include <variant>

namespace poseidon::triton {
namespace {
using namespace std::chrono_literals;

constexpr int kRetries = 3;

zenoh::Session open() {
  zenoh::init_log_from_env_or("off");  // a failed try is not worth a line. $RUST_LOG shows them
  // By the clock: a try takes no time when the port is closed, and Zenoh's open_timeout when a
  // frozen Core holds it open.
  const auto until = std::chrono::steady_clock::now() + 10s;
  const std::string nobody = no_core_answers();  // before a try, for no try mends a bad file
  for (;;) {
    try {
      return zenoh::Session::open(std::getenv("ZENOH_CONFIG") != nullptr
                                      ? zenoh::Config::from_env()
                                      : zenoh::Config::create_default());
    } catch (const zenoh::ZException&) {
      if (std::chrono::steady_clock::now() >= until) {
        throw std::runtime_error(nobody);
      }
      std::this_thread::sleep_for(100ms);
    }
  }
}

std::string random_id() {
  std::random_device device;
  std::string bytes(16, '\0');
  for (char& byte : bytes) {
    byte = static_cast<char>(device());
  }
  return bytes;
}
}  // namespace

std::string uuid_text(const std::string& bytes) {
  std::string text;
  for (const char byte : bytes) {
    text += std::format("{:02x}", static_cast<unsigned char>(byte));
  }
  for (const std::size_t dash : {8, 13, 18, 23}) {
    if (text.size() > dash) {
      text.insert(dash, 1, '-');
    }
  }
  return text;
}

std::string uuid_bytes(const std::string& text) {
  std::string bytes;
  for (std::size_t at = 0; at + 2 <= text.size(); at += 2) {
    at += text[at] == '-' ? 1 : 0;
    unsigned char byte = 0;
    const std::string_view pair = std::string_view{text}.substr(at, 2);
    std::from_chars(std::to_address(pair.begin()), std::to_address(pair.end()), byte, 16);
    bytes.push_back(static_cast<char>(byte));
  }
  if (bytes.size() != 16 || uuid_text(bytes) != text) {
    throw std::runtime_error("not a lowercase UUID: '" + text + "'");
  }
  return bytes;
}

std::string key_prefix(const v1::GetIdentityReply& core) {
  return "poseidon/" + uuid_text(core.participant_id()) + "/v1/";
}

std::string no_core_answers() {
  std::string where;
  if (const char* file = std::getenv("ZENOH_CONFIG"); file != nullptr) {
    try {
      where = zenoh::Config::from_env().get("connect/endpoints");  // a JSON list of strings
      std::erase(where, '"');
      if (where.starts_with('[')) {  // the list's own brackets, not those of tcp/[::1]:7447
        where = where.substr(1, where.size() - 2);
      }
    } catch (const zenoh::ZException&) {
      throw std::runtime_error(std::format(
          "$ZENOH_CONFIG names '{}', which is missing or not a valid Zenoh configuration", file));
    }
  }
  return std::format("no Core answers{}{}. It may have ended: its log says why",
                     where.empty() ? "" : " at ", where);
}

Client::Client(std::string client_id)
    : session_{open()}, id_{client_id.empty() ? random_id() : std::move(client_id)} {}

v1::RequestHeader Client::header() const {
  v1::RequestHeader header;
  header.set_client_id(id_);
  header.set_request_id(random_id());
  return header;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
std::vector<Answer> Client::get(const std::string& key, const std::string& payload,
                                std::chrono::milliseconds timeout, bool everyone) const {
  zenoh::Session::GetOptions options;
  options.payload = payload;
  options.timeout_ms = static_cast<std::uint64_t>(timeout.count());
  options.consolidation =
      zenoh::QueryConsolidation{zenoh::ConsolidationMode::Z_CONSOLIDATION_MODE_NONE};
  if (everyone) {
    options.target = zenoh::QueryTarget::Z_QUERY_TARGET_ALL;
  }
  const auto replies =
      session_.get(zenoh::KeyExpr{key}, "", zenoh::channels::FifoChannel{16}, std::move(options));
  std::vector<Answer> answers;
  for (auto got = replies.recv(); std::holds_alternative<zenoh::Reply>(got); got = replies.recv()) {
    const auto& reply = std::get<zenoh::Reply>(got);
    const bool sent = reply.is_ok();
    // The Core's own errors are plain text. Any other is Zenoh's, that time is up: no answer.
    if (!sent && reply.get_err().get_encoding().as_string() != "text/plain") {
      continue;
    }
    answers.push_back(
        {.ok = sent,
         .payload =
             (sent ? reply.get_ok().get_payload() : reply.get_err().get_payload()).as_string(),
         .key = sent ? std::string{reply.get_ok().get_keyexpr().as_string_view()} : key,
         .encoding =
             (sent ? reply.get_ok().get_encoding() : reply.get_err().get_encoding()).as_string()});
  }
  return answers;
}

std::string Client::ask(const std::string& key, const std::string& payload,
                        std::chrono::milliseconds timeout, bool hold_on) const {
  for (int attempt = 0; attempt <= kRetries; ++attempt, timeout *= 2) {
    const auto until = std::chrono::steady_clock::now() + timeout;
    std::vector<Answer> answers = get(key, payload, timeout);
    while (hold_on && answers.empty() && std::chrono::steady_clock::now() < until) {
      std::this_thread::sleep_for(100ms);
      answers = get(key, payload, timeout);
    }
    if (answers.empty()) {
      continue;
    }
    if (!answers.front().ok) {
      throw std::runtime_error(key + " could not read the request: " + answers.front().payload);
    }
    return answers.front().payload;
  }
  throw std::runtime_error("no Core answers on " + key);
}

std::vector<v1::GetIdentityReply> Client::cores(const std::string& wanted) const {
  v1::GetIdentityRequest request;
  *request.mutable_header() = header();
  std::vector<v1::GetIdentityReply> found;
  const auto here = [&found, &wanted] {
    return std::ranges::any_of(found, [&wanted](const v1::GetIdentityReply& core) {
      return wanted.empty() || wanted == core.participant_name() ||
             wanted == uuid_text(core.participant_id());
    });
  };
  const auto until = std::chrono::steady_clock::now() + kEdit;
  while (!here() && std::chrono::steady_clock::now() < until) {
    found.clear();
    for (const Answer& answer :
         get("poseidon/*/v1/catalog/identity", request.SerializeAsString(), kEdit, true)) {
      v1::GetIdentityReply core;
      if (answer.ok && core.ParseFromString(answer.payload) &&
          core.header().code() == v1::RESULT_CODE_OK) {
        found.push_back(core);
      }
    }
    if (!here()) {
      std::this_thread::sleep_for(100ms);  // a Core that just started has yet to declare its keys
    }
  }
  return found;
}

Client::Feed Client::subscribe(const std::string& key) const {
  return session_.declare_subscriber(zenoh::KeyExpr{key}, zenoh::channels::FifoChannel{4096});
}

}  // namespace poseidon::triton
