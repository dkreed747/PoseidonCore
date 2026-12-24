#pragma once

#include <map>
#include <mutex>
#include <ostream>
#include <streambuf>
#include <string>
#include <string_view>
#include <thread>

namespace poseidon {

class EscapedLines : public std::streambuf {
 public:
  explicit EscapedLines(std::ostream& out);
  ~EscapedLines() override;
  EscapedLines(const EscapedLines&) = delete;
  EscapedLines& operator=(const EscapedLines&) = delete;
  EscapedLines(EscapedLines&&) = delete;
  EscapedLines& operator=(EscapedLines&&) = delete;

 private:
  std::streamsize xsputn(const char* text, std::streamsize size) override;
  int_type overflow(int_type next) override;
  bool put(std::string_view text);

  std::ostream* out_;
  std::streambuf* to_;
  std::mutex mutex_;
  std::map<std::thread::id, std::string> unfinished_;
};

}  // namespace poseidon
