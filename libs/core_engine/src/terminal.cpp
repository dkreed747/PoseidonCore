#include "poseidon/core/engine/terminal.hpp"

#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace poseidon {
namespace {
std::string escaped(std::string_view text) {
  std::string shown;
  for (const char each : text) {
    const auto byte = static_cast<unsigned char>(each);
    const bool ascii_control = (byte < 0x20 && each != '\n' && each != '\t') || byte == 0x7f;
    const bool latin_control = byte >= 0x80 && byte < 0xa0 && shown.ends_with('\xc2');
    if (latin_control) {
      shown.pop_back();
    }
    shown += ascii_control || latin_control ? std::format("\\x{:02x}", byte) : std::string{each};
  }
  return shown;
}
}  // namespace

EscapedLines::EscapedLines(std::ostream& out) : out_{&out}, to_{out.rdbuf(this)} {}

EscapedLines::~EscapedLines() {
  for (const auto& [thread, text] : unfinished_) {
    put(text);
  }
  out_->rdbuf(to_);
}

std::streamsize EscapedLines::xsputn(const char* text, std::streamsize size) {
  const std::string_view added{text, static_cast<std::size_t>(size)};
  const std::size_t whole = added.rfind('\n') + 1;
  const std::scoped_lock lock{mutex_};
  std::string& line = unfinished_[std::this_thread::get_id()];
  line += added.substr(0, whole);
  const bool written = whole == 0 || put(std::exchange(line, {}));
  line += added.substr(whole);
  if (line.empty()) {
    unfinished_.erase(std::this_thread::get_id());
  }
  return written ? size : 0;
}

EscapedLines::int_type EscapedLines::overflow(int_type next) {
  const char each = traits_type::to_char_type(next);
  return xsputn(&each, 1) == 1 ? next : traits_type::eof();
}

bool EscapedLines::put(std::string_view text) {
  const std::string shown = escaped(text);
  const auto length = static_cast<std::streamsize>(shown.size());
  return to_->sputn(shown.data(), length) == length && to_->pubsync() == 0;
}

}  // namespace poseidon
