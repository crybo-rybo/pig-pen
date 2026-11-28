/// @file prompt_file.cpp
/// @brief Prompt file decode and encode through Scrydantic's reflected codec;
/// the contract is in the header.
#include "agent/prompt_file.hpp"

#include "core/prompt.hpp"

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <scrydantic/scrydantic.hpp>
#include <string>
#include <utility>

namespace pigpen::agent {
namespace {

/// @brief Puts `prefix` and ": " in front of every line of `message`.
[[nodiscard]] std::string prefixed(const std::string &prefix,
                                   const std::string_view message) {
  std::string result;
  for (std::size_t start = 0; start <= message.size();) {
    const auto end = std::min(message.find('\n', start), message.size());
    if (!result.empty()) {
      result += '\n';
    }
    result += prefix + ": ";
    result += message.substr(start, end - start);
    start = end + 1;
  }
  return result;
}

} // namespace

std::expected<core::PromptTemplates, std::string>
decode_prompts(const std::string_view json) {
  auto decoded = scrydantic::decode<core::PromptTemplates>(json);
  if (!decoded) {
    return std::unexpected(std::move(decoded.error().message));
  }
  if (auto valid = core::validate_prompts(*decoded); !valid) {
    return std::unexpected(std::move(valid.error()));
  }
  return std::move(*decoded);
}

std::expected<core::PromptTemplates, std::string>
load_prompt_file(const std::filesystem::path &path) {
  std::ifstream stream{path, std::ios::binary};
  const std::string text{std::istreambuf_iterator<char>{stream}, {}};
  if (!stream.is_open() || stream.bad()) {
    return std::unexpected(path.string() + ": cannot read the prompt file");
  }
  return decode_prompts(text).transform_error(
      [&path](const std::string &error) {
        return prefixed(path.string(), error);
      });
}

std::expected<std::string, std::string>
encode_prompts(const core::PromptTemplates &prompts) {
  auto encoded = scrydantic::encode(prompts);
  if (!encoded) {
    return std::unexpected("could not encode the prompt templates: " +
                           encoded.error().message);
  }
  return std::move(encoded->text);
}

} // namespace pigpen::agent
