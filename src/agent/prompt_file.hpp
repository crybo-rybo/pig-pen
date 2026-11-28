/// @file prompt_file.hpp
/// @brief Prompt templates as JSON: the prompt file loader, and the canonical
/// encoding.
///
/// A prompt file is one JSON object whose keys are PromptTemplates members.
/// An absent key keeps its built-in text, and an unknown key is an error.
/// docs/prompts.md describes the format.
#pragma once

#include "core/prompt_templates.hpp"

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace pigpen::agent {

/// @brief Decodes a JSON object of templates, and validates the result with
/// core::validate_prompts().
/// @return The templates, or the Scrydantic issues (one `<path> <reason>`
/// line each, such as `$.limits must be a string`) or the validation error.
[[nodiscard]] std::expected<core::PromptTemplates, std::string>
decode_prompts(std::string_view json);

/// @brief Reads and decodes a prompt file, as decode_prompts() does.
/// @return The templates, or an error whose every line begins with the path
/// as given, such as `my.json: $ contains unknown member "limit"`.
[[nodiscard]] std::expected<core::PromptTemplates, std::string>
load_prompt_file(const std::filesystem::path &path);

/// @brief The templates as canonical JSON (keys in lexical order), which
/// decode_prompts() reads back to the same value.
/// @return The text, or an error when a template is not valid UTF-8.
[[nodiscard]] std::expected<std::string, std::string>
encode_prompts(const core::PromptTemplates &prompts);

} // namespace pigpen::agent
