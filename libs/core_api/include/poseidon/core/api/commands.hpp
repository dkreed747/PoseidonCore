#pragma once

#include <concepts>
#include <string>
#include <vector>

#include "poseidon/triton/v1/triton.pb.h"

namespace poseidon::api {

template <class... Requests>
struct Commands {
  template <class Request>
  static constexpr bool kHas = (std::same_as<Request, Requests> || ...);
  static std::vector<std::string> keys() {
    return {Requests::descriptor()->options().GetExtension(triton::v1::operation).key()...};
  }
};

using NeedControl = Commands<triton::v1::StartMissionRequest, triton::v1::CleanLibraryRequest,
                             triton::v1::DeleteTreeRequest, triton::v1::SaveTreeRequest,
                             triton::v1::EditTreeRequest>;

}  // namespace poseidon::api
