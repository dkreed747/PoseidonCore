#pragma once

#include <ostream>
#include <streambuf>

namespace poseidon {

class ControlsEscaped : public std::streambuf {
 public:
  explicit ControlsEscaped(std::ostream& out);
  ~ControlsEscaped() override;
  ControlsEscaped(const ControlsEscaped&) = delete;
  ControlsEscaped& operator=(const ControlsEscaped&) = delete;
  ControlsEscaped(ControlsEscaped&&) = delete;
  ControlsEscaped& operator=(ControlsEscaped&&) = delete;

 private:
  std::streamsize xsputn(const char* text, std::streamsize size) override;
  int_type overflow(int_type next) override;
  int sync() override;

  std::ostream* out_;
  std::streambuf* to_;
};

}  // namespace poseidon
