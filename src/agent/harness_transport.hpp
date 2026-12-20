/// @file harness_transport.hpp
/// @brief ITurnTransport implemented over harnesscpp::Harness and
/// harnesscpp::Conversation — the one real transport; tests use scripted ones.
#pragma once

#include "core/config.hpp"
#include "core/turn_transport.hpp"

#include <harnesscpp/harnesscpp.hpp>

#include <optional>

namespace pigpen::agent {

/// Pig Pen's provider and turn policies, shared with scripted integration
/// tests.
[[nodiscard]] harnesscpp::Config harness_config(const core::Config &config,
                                                std::string api_key = {});

struct HarnessToolObservers {
  std::function<std::optional<harnesscpp::ToolRejection>(
      const harnesscpp::ToolRequest &)>
      on_tool_request{};
  std::function<void(const harnesscpp::ToolCall &)> on_tool_call{};
  std::function<void()> on_turn_finished{};
};

/// @brief Sends one model turn at a time through harnesscpp::Harness.
///
/// Callbacks are delivered from Harness::update() on the pump thread, never
/// concurrently. The harnesscpp::Turn handle is the whole state: it reports
/// whether a turn is still live, and destruction cancels and disconnects it so
/// no callback can outlive this transport.
class HarnessTurnTransport final : public core::ITurnTransport {
public:
  HarnessTurnTransport(harnesscpp::Harness &harness,
                       harnesscpp::Conversation &conversation,
                       HarnessToolObservers observers = {});
  /// @brief Cancels any turn still in flight and stops its delivery.
  ~HarnessTurnTransport() override;

  HarnessTurnTransport(const HarnessTurnTransport &) = delete;
  HarnessTurnTransport &operator=(const HarnessTurnTransport &) = delete;

  /// @brief Start one model turn.
  /// @return An error while the previous turn has not delivered its terminal
  /// callback, or when harnesscpp rejects the send.
  [[nodiscard]] std::expected<void, std::string>
  send(std::string user_message, core::TurnCallbacks callbacks) override;
  bool cancel() noexcept override;

private:
  harnesscpp::Harness &harness_;
  harnesscpp::Conversation &conversation_;
  HarnessToolObservers observers_;
  std::optional<harnesscpp::Turn> turn_{};
};

} // namespace pigpen::agent
