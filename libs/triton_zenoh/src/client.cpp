#include "poseidon/triton/client.hpp"

#include <cstdlib>
#include <format>
#include <random>
#include <thread>
#include <variant>

namespace poseidon::triton {
namespace {
using namespace std::chrono_literals;

constexpr int kRetries = 3;
constexpr std::size_t kWaitingAnswers = 16;  // Zenoh holds the rest back

zenoh::Session open() {
  zenoh::init_log_from_env_or("off");  // a failed try is not worth a line. $RUST_LOG shows them
  for (int tries = 0;; ++tries) {
    try {
      return zenoh::Session::open(std::getenv("ZENOH_CONFIG") != nullptr
                                      ? zenoh::Config::from_env()
                                      : zenoh::Config::create_default());
    } catch (const zenoh::ZException&) {
      if (tries == 100) {
        throw std::runtime_error("cannot reach Zenoh. $ZENOH_CONFIG names its configuration file");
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

std::string key_prefix(const v1::GetIdentityReply& core) {
  return "poseidon/" + uuid_text(core.participant_id()) + "/v1/";
}

Client::Client() : session_{open()}, id_{random_id()} {}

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
  const auto replies = session_.get(
      zenoh::KeyExpr{key}, "", zenoh::channels::FifoChannel{kWaitingAnswers}, std::move(options));
  std::vector<Answer> answers;
  for (auto got = replies.recv(); std::holds_alternative<zenoh::Reply>(got); got = replies.recv()) {
    const auto& reply = std::get<zenoh::Reply>(got);
    if (reply.is_ok()) {
      const zenoh::Sample& sample = reply.get_ok();
      answers.push_back({.ok = true,
                         .payload = sample.get_payload().as_string(),
                         .key = std::string{sample.get_keyexpr().as_string_view()},
                         .encoding = sample.get_encoding().as_string()});
    } else {
      const zenoh::ReplyError& error = reply.get_err();
      answers.push_back({.ok = false,
                         .payload = error.get_payload().as_string(),
                         .key = key,
                         .encoding = error.get_encoding().as_string()});
    }
  }
  return answers;
}

std::string Client::ask(const std::string& key, const std::string& payload,
                        std::chrono::milliseconds timeout) const {
  for (int attempt = 0; attempt <= kRetries; ++attempt, timeout *= 2) {
    const std::vector<Answer> answers = get(key, payload, timeout);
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

std::vector<v1::GetIdentityReply> Client::cores() const {
  v1::GetIdentityRequest request;
  *request.mutable_header() = header();
  std::vector<v1::GetIdentityReply> found;
  const auto until = std::chrono::steady_clock::now() + kEdit;
  while (found.empty() && std::chrono::steady_clock::now() < until) {
    for (const Answer& answer :
         get("poseidon/*/v1/catalog/identity", request.SerializeAsString(), kEdit, true)) {
      v1::GetIdentityReply core;
      if (answer.ok && core.ParseFromString(answer.payload) &&
          core.header().code() == v1::RESULT_CODE_OK) {
        found.push_back(core);
      }
    }
    if (found.empty()) {
      std::this_thread::sleep_for(100ms);  // a Core that just started has yet to declare its keys
    }
  }
  return found;
}

Client::Feed Client::subscribe(const std::string& key) const {
  return session_.declare_subscriber(zenoh::KeyExpr{key}, zenoh::channels::FifoChannel{4096});
}

}  // namespace poseidon::triton
