#include "poseidon/core/engine/terminal.hpp"

#include <cstddef>
#include <format>
#include <string>
#include <string_view>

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

ControlsEscaped::ControlsEscaped(std::ostream& out) : out_{&out}, to_{out.rdbuf(this)} {}
ControlsEscaped::~ControlsEscaped() { out_->rdbuf(to_); }

std::streamsize ControlsEscaped::xsputn(const char* text, std::streamsize size) {
  const std::string shown = escaped({text, static_cast<std::size_t>(size)});
  const auto length = static_cast<std::streamsize>(shown.size());
  return to_->sputn(shown.data(), length) == length ? size : 0;
}

ControlsEscaped::int_type ControlsEscaped::overflow(int_type next) {
  const char each = traits_type::to_char_type(next);
  return xsputn(&each, 1) == 1 ? next : traits_type::eof();
}

int ControlsEscaped::sync() { return to_->pubsync(); }

}  // namespace poseidon
