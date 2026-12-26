#include "poseidon/triton/client.hpp"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <memory>
#include <random>
#include <thread>
#include <variant>

#include "poseidon/triton/proof.hpp"

namespace poseidon::triton {
namespace {
using namespace std::chrono_literals;

constexpr int kRetries = 3;
const std::string kEveryone = "poseidon/*/v1/catalog/identity";

zenoh::Session open() {
  zenoh::init_log_from_env_or("off");
  const auto until = std::chrono::steady_clock::now() + 10s;
  const std::string nobody = no_core_answers();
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

std::string core_of(const std::string& key) { return key.substr(0, key.find("/v1/")); }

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

std::string no_core_answers() {
  std::string where;
  if (const char* file = std::getenv("ZENOH_CONFIG"); file != nullptr) {
    try {
      where = zenoh::Config::from_env().get("connect/endpoints");
      std::erase(where, '"');
      if (where.starts_with('[')) {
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

Client::Client(std::string principal, std::string secret)
    : session_{open()}, principal_{std::move(principal)}, secret_{std::move(secret)} {}

void Client::learn(const std::string& key, const v1::ReplyHeader& header) const {
  if (!header.challenge().empty()) {
    challenges_[core_of(key)] = header.challenge();
  }
}

std::string Client::with_proof(const std::string& key, std::string request) const {
  return secret_.empty() ? std::move(request) : proven(key, std::move(request), secret_);
}

v1::RequestHeader Client::header(const std::string& key) const {
  v1::RequestHeader header;
  if (!secret_.empty()) {
    header.set_challenge(challenges_[core_of(key)]);
  }
  header.set_principal(principal_);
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
    if (!everyone) {
      break;
    }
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
         get(kEveryone, sealed(kEveryone, v1::GetIdentityRequest{}), kEdit, true)) {
      v1::GetIdentityReply core;
      if (answer.ok && core.ParseFromString(answer.payload) &&
          core.header().code() == v1::RESULT_CODE_OK) {
        learn(key_prefix(core), core.header());
        found.push_back(core);
      }
    }
    if (!here()) {
      std::this_thread::sleep_for(100ms);
    }
  }
  return found;
}

Client::Feed Client::subscribe(const std::string& key) const {
  return session_.declare_subscriber(zenoh::KeyExpr{key}, zenoh::channels::FifoChannel{4096});
}

}  // namespace poseidon::triton
