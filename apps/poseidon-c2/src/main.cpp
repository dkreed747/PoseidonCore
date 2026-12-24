#include <httplib.h>
#include <sys/socket.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <iostream>
#include <memory>
#include <optional>
#include <regex>
#include <semaphore>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <variant>

#include "poseidon/triton/client.hpp"

namespace {
namespace msg = poseidon::triton::v1;
using namespace std::chrono_literals;
using httplib::Request;
using httplib::Response;
using poseidon::triton::Client;

constexpr std::size_t kConnections = 64;
constexpr std::ptrdiff_t kPages = 32;
constexpr std::size_t kWaitingSamples = 4096;
constexpr std::size_t kLargestMessage = (std::size_t{16} << 20U) - 4096;

std::set<std::string> operations() {
  std::set<std::string> keys;
  const auto* triton = msg::GetIdentityRequest::descriptor()->file();
  for (int i = 0; i < triton->message_type_count(); ++i) {
    const auto& options = triton->message_type(i)->options();
    if (options.HasExtension(msg::operation)) {
      keys.insert(options.GetExtension(msg::operation).key());
    }
  }
  return keys;
}

bool from_this_page(const Request& request) {
  static const std::regex kThisMachine{R"((localhost|127\.0\.0\.1)(:\d+)?)"};
  const std::string host = request.get_header_value("Host");
  return std::regex_match(host, kThisMachine) &&
         (!request.has_header("Origin") || request.get_header_value("Origin") == "http://" + host);
}

std::chrono::milliseconds patience(const Request& request) {
  static const std::regex kWait{R"(wait=(\d{1,2}))"};
  const std::string prefer = request.get_header_value("Prefer");
  std::smatch seconds;
  return std::regex_match(prefer, seconds, kWait) ? std::chrono::seconds{std::stoi(seconds[1])}
                                                  : poseidon::triton::kEdit;
}

void pass_on(const Client& client, const Request& request, Response& response) {
  static const std::set<std::string> kOperations = operations();
  const std::string operation = request.matches[1];
  if (!kOperations.contains(operation)) {
    response.status = httplib::NotFound_404;
    response.set_content("Triton has no operation " + operation, "text/plain");
    return;
  }
  const auto answers = client.get(request.path.substr(1), request.body, patience(request));
  if (answers.empty()) {
    response.status = httplib::GatewayTimeout_504;
    response.set_content("the robot does not answer", "text/plain");
    return;
  }
  response.status = answers.front().ok ? httplib::OK_200 : httplib::BadRequest_400;
  response.set_content(answers.front().payload,
                       answers.front().ok ? "application/x-protobuf" : "text/plain");
}

std::string event(const zenoh::Sample& sample) {
  std::string line = std::format("data: {} ", sample.get_keyexpr().as_string_view());
  for (const std::uint8_t byte : sample.get_payload().as_vector()) {
    line += std::format("{:02x}", byte);
  }
  return line + "\n\n";
}

void follow(const Client& client, Response& response) {
  static std::counting_semaphore<kPages> free{kPages};
  if (!free.try_acquire()) {
    response.status = httplib::ServiceUnavailable_503;
    response.set_content("too many pages are open", "text/plain");
    return;
  }
  const auto feed =
      std::make_shared<zenoh::Subscriber<zenoh::channels::RingHandler<zenoh::Sample>>>(
          client.session().declare_subscriber(zenoh::KeyExpr{"poseidon/*/v1/status/*"},
                                              zenoh::channels::RingChannel{kWaitingSamples}));
  response.set_header("Cache-Control", "no-store");
  response.set_chunked_content_provider(
      "text/event-stream",
      [feed, quiet_since = std::optional<std::chrono::steady_clock::time_point>{}](
          std::size_t /*sent*/, httplib::DataSink& sink) mutable {
        std::string text;
        for (auto got = feed->handler().try_recv(); std::holds_alternative<zenoh::Sample>(got);
             got = feed->handler().try_recv()) {
          text += event(std::get<zenoh::Sample>(got));
        }
        const auto now = std::chrono::steady_clock::now();
        if (text.empty() && quiet_since && now - *quiet_since < 1s) {
          std::this_thread::sleep_for(20ms);
          return true;
        }
        quiet_since = now;
        text += text.empty() ? ":\n\n" : "";
        return sink.write(text.data(), text.size());
      },
      [](bool /*sent*/) { free.release(); });
}

std::string page() {
  const char* folder = std::getenv("POSEIDON_C2_PAGE");
  return folder != nullptr ? folder
                           : std::filesystem::read_symlink("/proc/self/exe").parent_path() /
                                 "../share/poseidon-c2";
}

int serve(const std::string& address, int port) {
  const Client client;
  httplib::Server server;
  server.new_task_queue = [] {
    return new httplib::ThreadPool(kConnections);  // NOLINT(cppcoreguidelines-owning-memory)
  };
  server.set_keep_alive_max_count(1);
  server.set_payload_max_length(kLargestMessage);
  server.set_tcp_nodelay(true);
  server.set_socket_options([](socket_t socket) {
    const int yes = 1;
    setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
  });
  server.set_default_headers({{"Content-Security-Policy",
                               "default-src 'self'; img-src 'self' data:; frame-ancestors 'none'"},
                              {"X-Content-Type-Options", "nosniff"}});
  server.set_pre_routing_handler([](const Request& request, Response& response) {
    if (from_this_page(request)) {
      return httplib::Server::HandlerResponse::Unhandled;
    }
    response.status = httplib::Forbidden_403;
    response.set_content("Poseidon C2 answers only its own page, at localhost", "text/plain");
    return httplib::Server::HandlerResponse::Handled;
  });
  server.Post(R"(/poseidon/[0-9a-f-]{36}/v1/(.+))",
              [&client](const Request& request, Response& response) {
                pass_on(client, request, response);
              });
  server.Get("/status",
             [&client](const Request&, Response& response) { follow(client, response); });
  if (const std::string folder = page(); !server.set_mount_point("/", folder)) {
    throw std::runtime_error("no page at " + folder);
  }
  if (!server.bind_to_port(address, port)) {
    throw std::runtime_error(std::format("cannot listen on {}:{}", address, port));
  }
  std::cout << std::format("Poseidon C2: http://localhost:{}\n", port) << std::flush;
  return server.listen_after_bind() ? 0 : 1;
}

int run(std::span<char*> words) {
  static const std::regex kEndpoint{R"((.+):(\d{1,5}))"};
  const std::string endpoint = words.size() > 1 ? words[1] : "127.0.0.1:8600";
  std::smatch parts;
  if (words.size() > 2 || !std::regex_match(endpoint, parts, kEndpoint)) {
    std::cerr << "usage: poseidon-c2 [address:port], 127.0.0.1:8600 if left out\n";
    return 2;
  }
  const int port = std::stoi(parts[2]);
  if (port < 1 || port > 65535) {
    throw std::runtime_error(std::format("no port {}: they go from 1 to 65535", port));
  }
  return serve(parts[1], port);
}

}  // namespace

int main(int argc, char** argv) {
  try {
    return run({argv, static_cast<std::size_t>(argc)});
  } catch (const std::exception& error) {
    std::cerr << "poseidon-c2: " << error.what() << '\n';
    return 1;
  }
}
