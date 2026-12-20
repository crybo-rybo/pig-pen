/// @file harness_transport_tests.cpp
/// @brief Exercise Pig Pen's real bindings and transport with all of
/// harnesscpp's shipping runtime (libcurl, provider codec, dispatch, and
/// history) against a scripted HTTP server on loopback, without a model server.
#include "agent/harness_transport.hpp"

#include "agent/world_tool_binding.hpp"

#include <catch2/catch_test_macros.hpp>
#include <harnesscpp/testing/scripted_server.hpp>
#include <harnesscpp/testing/streams.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace std::chrono_literals;
using harnesscpp::testing::openai_error_body;
using harnesscpp::testing::openai_text_stream;
using harnesscpp::testing::openai_tool_stream;
using pigpen::core::TurnStatus;

harnesscpp::ToolRegistry
make_registry(std::shared_ptr<pigpen::agent::WorldToolBinding> binding) {
  harnesscpp::ToolRegistry registry;
  REQUIRE(registry.add(std::move(binding)));
  return registry;
}

harnesscpp::testing::ScriptedServer make_server() {
  auto created = harnesscpp::testing::ScriptedServer::create();
  REQUIRE(created.has_value());
  return std::move(*created);
}

harnesscpp::Harness
make_harness(pigpen::core::Config config,
             std::shared_ptr<pigpen::agent::WorldToolBinding> binding,
             const harnesscpp::testing::ScriptedServer &server,
             const std::size_t max_result_bytes) {
  config.base_url = server.url();
  config.model = "scripted-pig";
  auto provider = pigpen::agent::harness_config(config);
  provider.limits.max_tool_result_bytes = max_result_bytes;
  // libcurl notices a cancelled turn within this bound.
  provider.timeouts.shutdown = 20ms;
  // Reproducible backoff for the retry test.
  provider.retry.jitter_ratio = 0;
  auto created =
      harnesscpp::Harness::create(provider, make_registry(std::move(binding)));
  REQUIRE(created.has_value());
  return std::move(*created);
}

harnesscpp::Conversation make_conversation() {
  auto created = harnesscpp::Conversation::create();
  REQUIRE(created.has_value());
  return std::move(*created);
}

template <typename Predicate>
void pump_until(harnesscpp::Harness &harness, Predicate done,
                harnesscpp::UpdateOptions options = {}) {
  const auto deadline = std::chrono::steady_clock::now() + 5s;
  while (!done() && std::chrono::steady_clock::now() < deadline) {
    harness.update(options);
    std::this_thread::sleep_for(1ms);
  }
  REQUIRE(done());
}

struct ScriptedWorld {
  explicit ScriptedWorld(pigpen::core::Config config = {},
                         std::size_t max_result_bytes = 4096)
      : binding(
            std::make_shared<pigpen::agent::WorldToolBinding>(world, config)),
        harness(make_harness(config, binding, server, max_result_bytes)),
        conversation(make_conversation()),
        transport(harness, conversation,
                  {.on_tool_request = [this](const harnesscpp::ToolRequest &)
                       -> std::optional<harnesscpp::ToolRejection> {
                     return binding->admit(logging_failed);
                   },
                   .on_tool_call =
                       [this](const harnesscpp::ToolCall &call) {
                         binding->observe(call);
                         calls.push_back(call);
                       },
                   .on_turn_finished =
                       [this] { binding->flush_pending_activity(); }}) {
    binding->on_activity = [this](pigpen::core::ToolActivity activity) {
      activities.push_back(std::move(activity));
    };
  }

  void enqueue(std::string body) {
    server.enqueue({.body_chunks = {std::move(body)}});
  }

  void send() {
    outcome.reset();
    REQUIRE(transport.send("Continue.", {.on_finished = [this](auto result) {
                             outcome = std::move(result);
                           }}));
  }

  void finish() {
    pump_until(harness, [this] { return outcome.has_value(); });
  }

  pigpen::world::World world{37};
  std::shared_ptr<pigpen::agent::WorldToolBinding> binding;
  harnesscpp::testing::ScriptedServer server{make_server()};
  harnesscpp::Harness harness;
  harnesscpp::Conversation conversation;
  pigpen::agent::HarnessTurnTransport transport;
  std::vector<pigpen::core::ToolActivity> activities;
  std::vector<harnesscpp::ToolCall> calls;
  std::optional<pigpen::core::TurnOutcome> outcome;
  bool logging_failed{false};
};

} // namespace

static_assert(
    schemacpp::input_schema_v<pigpen::agent::DirectionArguments> ==
    R"({"additionalProperties":false,"properties":{"direction":{"description":"Cardinal direction: north, south, east, or west","enum":["north","south","east","west"],"type":"string"}},"required":["direction"],"type":"object"})");

TEST_CASE("harnesscpp publicly encodes typed arguments and responses for "
          "observability") {
  pigpen::world::World world{9};
  pigpen::core::WorldTools tools{world};
  const auto moved = tools.move(pigpen::world::Direction::east);
  const auto arguments = schemacpp::encode(pigpen::agent::DirectionArguments{
      .direction = pigpen::world::Direction::east});
  const auto wire = pigpen::agent::to_wire(moved, 3U);
  const auto response = schemacpp::encode(wire);

  REQUIRE(arguments.has_value());
  REQUIRE(response.has_value());
  CHECK(arguments->text == R"({"direction":"east"})");
  const auto response_json = nlohmann::json::parse(response->text);
  CHECK(response_json.at("ok") == true);
  CHECK(response_json.at("position") == nlohmann::json{{"x", 6}, {"y", 5}});
  CHECK(response_json.at("calls_remaining_this_turn") == 3);
  CHECK_FALSE(response_json.contains("reason"));
  CHECK_FALSE(response_json.contains("result"));
}

TEST_CASE("world tools export their reflected contract without a harness") {
  pigpen::world::World world{37};
  const auto registry =
      make_registry(std::make_shared<pigpen::agent::WorldToolBinding>(
          world, pigpen::core::Config{}));
  auto manifest = registry.to_json();
  REQUIRE(manifest);
  const auto tools = nlohmann::json::parse(manifest->text).at("tools");
  REQUIRE(tools.size() == 3);
  CHECK(tools[0].at("name") == "move");
  CHECK(tools[1].at("name") == "look");
  CHECK(tools[2].at("name") == "eat");
  CHECK(tools[0].at("input_schema") ==
        nlohmann::json::parse(
            schemacpp::input_schema_v<pigpen::agent::DirectionArguments>));
  CHECK(tools[2].at("input_schema") ==
        nlohmann::json::parse(R"({"additionalProperties":false,)"
                              R"("properties":{},"required":[],)"
                              R"("type":"object"})"));
  CHECK(world.position() == pigpen::world::World::spawn);
}

TEST_CASE(
    "harnesscpp bounds requested calls across batches and resets each turn") {
  ScriptedWorld run;
  run.enqueue(openai_tool_stream({
      {.id = "bad", .name = "move", .arguments = R"({"direction":"up"})"},
      {.id = "first", .name = "move", .arguments = R"({"direction":"east"})"},
  }));
  run.enqueue(openai_tool_stream({
      {.id = "unknown", .name = "fly", .arguments = "{}"},
      {.id = "second", .name = "move", .arguments = R"({"direction":"east"})"},
      {.id = "excess", .name = "move", .arguments = R"({"direction":"east"})"},
      {.id = "excess-look",
       .name = "look",
       .arguments = R"({"direction":"north"})"},
  }));
  run.enqueue(openai_text_stream("Moved twice."));
  run.send();
  run.finish();

  REQUIRE(run.outcome->status == TurnStatus::completed);
  REQUIRE(run.outcome->tool_stats);
  // One request per round: two tool rounds, then the final answer.
  CHECK(run.outcome->attempts == 3);
  CHECK(run.outcome->tool_stats->rounds == 2);
  CHECK(run.outcome->tool_stats->calls == 6);
  CHECK(run.outcome->tool_stats->rejected_calls == 2);
  CHECK_FALSE(run.outcome->tool_stats->round_limit_reached);
  REQUIRE(run.activities.size() == 2);
  CHECK(run.world.position() == (pigpen::world::Position{7, 5}));
  REQUIRE(run.calls.size() == 6);
  CHECK(run.calls[0].is_error);
  CHECK(run.calls[0].result.text.find("north, south, east, west") !=
        std::string::npos);
  CHECK(run.calls[2].result.text.find("known tools: eat, look, move") !=
        std::string::npos);
  CHECK(run.calls[4].is_error);
  CHECK(run.calls[5].is_error);
  CHECK(run.calls[4].result.text.find("tool call limit") != std::string::npos);

  const auto &activity = run.activities[1];
  CHECK(activity.call_id == "second");
  CHECK(activity.harness_turn_id == run.calls[3].turn_id.value);
  CHECK(activity.round == 2);
  CHECK(activity.index == 1);
  CHECK(activity.arguments_json == run.calls[3].arguments.text);
  CHECK(activity.result_json == run.calls[3].result.text);
  // Call 0 (bad args) spent 1 slot, so call 1 ("first") reports 2 remaining;
  // call 2 (unknown "fly") spent slot 3, so call 3 ("second") reports 0.
  CHECK(nlohmann::json::parse(run.activities[0].result_json)
            .at("calls_remaining_this_turn") == 2);
  CHECK(nlohmann::json::parse(run.activities[1].result_json)
            .at("calls_remaining_this_turn") == 0);
  const auto requests = run.server.requests();
  REQUIRE(requests.size() == 3);
  // harnesscpp leaves tool_choice alone while budget remains. Once the budget
  // is spent, the follow-up request forbids tool calls on the wire. It still
  // declares the tools, so the earlier tool history stays valid.
  CHECK_FALSE(nlohmann::json::parse(requests[0].body).contains("tool_choice"));
  CHECK_FALSE(nlohmann::json::parse(requests[1].body).contains("tool_choice"));
  const auto body = nlohmann::json::parse(requests.back().body);
  CHECK(body.at("tool_choice") == "none");
  CHECK(body.at("tools").size() == 3);
  bool found = false;
  for (const auto &message : body.at("messages")) {
    if (message.value("tool_call_id", "") == "second") {
      CHECK(message.at("content") == activity.result_json);
      found = true;
    }
  }
  CHECK(found);

  run.enqueue(openai_tool_stream({
      {.id = "new-turn",
       .name = "move",
       .arguments = R"({"direction":"west"})"},
  }));
  run.enqueue(openai_text_stream("Moved west."));
  run.send();
  run.finish();
  REQUIRE(run.outcome->status == TurnStatus::completed);
  REQUIRE(run.outcome->tool_stats);
  CHECK(run.outcome->tool_stats->calls == 1);
  CHECK(run.outcome->tool_stats->rejected_calls == 0);
  REQUIRE(run.activities.size() == 3);
  // A new turn gets a fresh budget, so its first request allows tools again.
  CHECK_FALSE(nlohmann::json::parse(run.server.requests()[3].body)
                  .contains("tool_choice"));
  CHECK(run.activities.back().harness_turn_id !=
        run.activities.front().harness_turn_id);
  CHECK(run.activities.back().round == 1);
  CHECK(nlohmann::json::parse(run.activities.back().result_json)
            .at("calls_remaining_this_turn") == 3);
  CHECK(run.world.position() == (pigpen::world::Position{6, 5}));
}

TEST_CASE(
    "round limits preserve executed actions and history for the next turn") {
  pigpen::core::Config config;
  config.max_tool_rounds = 1;
  ScriptedWorld run{config};
  run.enqueue(openai_tool_stream({
      {.id = "executed",
       .name = "move",
       .arguments = R"({"direction":"east"})"},
  }));
  run.enqueue(openai_tool_stream({
      {.id = "dropped-move",
       .name = "move",
       .arguments = R"({"direction":"east"})"},
      {.id = "dropped-eat", .name = "eat", .arguments = "{}"},
  }));
  run.send();
  run.finish();
  REQUIRE(run.outcome->status == TurnStatus::completed);
  REQUIRE(run.outcome->tool_stats);
  CHECK(run.outcome->attempts == 2);
  CHECK(run.outcome->tool_stats->round_limit_reached);
  CHECK(run.outcome->tool_stats->unexecuted_calls == 2);
  CHECK(run.outcome->tool_stats->calls == 1);
  CHECK(run.outcome->tool_stats->rounds == 1);
  CHECK(run.world.position() == (pigpen::world::Position{6, 5}));
  REQUIRE(run.activities.size() == 1);
  auto history = run.conversation.to_json();
  REQUIRE(history);
  CHECK(history->text.find("executed") != std::string::npos);
  CHECK(history->text.find("dropped-") == std::string::npos);

  run.enqueue(openai_text_stream("Continuing from the actual position."));
  run.send();
  run.finish();
  REQUIRE(run.outcome->status == TurnStatus::completed);
  const auto request = run.server.requests().back().body;
  CHECK(request.find("executed") != std::string::npos);
  CHECK(request.find("dropped-") == std::string::npos);
}

TEST_CASE("logging failure stops a batch after an action without discarding "
          "history") {
  ScriptedWorld run;
  run.binding->on_activity = [&run](pigpen::core::ToolActivity activity) {
    run.activities.push_back(std::move(activity));
    run.logging_failed = true;
  };
  run.enqueue(openai_tool_stream({
      {.id = "last-action",
       .name = "move",
       .arguments = R"({"direction":"east"})"},
      {.id = "refused", .name = "move", .arguments = R"({"direction":"east"})"},
  }));
  run.enqueue(openai_text_stream("Episode complete."));
  run.send();
  run.finish();
  REQUIRE(run.outcome->status == TurnStatus::completed);
  REQUIRE(run.outcome->tool_stats);
  CHECK(run.outcome->tool_stats->calls == 2);
  CHECK(run.outcome->tool_stats->rejected_calls == 1);
  CHECK(run.world.position() == (pigpen::world::Position{6, 5}));
  REQUIRE(run.activities.size() == 1);
  REQUIRE(run.calls.size() == 2);
  CHECK(run.calls[1].is_error);
  CHECK(run.calls[1].result.text.find("episode log failed") !=
        std::string::npos);
  auto history = run.conversation.to_json();
  REQUIRE(history);
  CHECK(history->text.find("last-action") != std::string::npos);
  CHECK(history->text.find("refused") != std::string::npos);
}

TEST_CASE("eating the final positive item refuses later actions in the batch") {
  ScriptedWorld run;
  std::vector<pigpen::world::Position> positive_cells;
  for (const auto &placement : run.world.items()) {
    if (pigpen::world::item_reward(placement.item) > 0) {
      positive_cells.push_back(placement.position);
    }
  }
  REQUIRE_FALSE(positive_cells.empty());
  using pigpen::world::Direction;
  for (const auto cell : positive_cells) {
    while (run.world.position().x != cell.x) {
      REQUIRE(run.world
                  .move(run.world.position().x < cell.x ? Direction::east
                                                        : Direction::west)
                  .ok);
    }
    while (run.world.position().y != cell.y) {
      REQUIRE(run.world
                  .move(run.world.position().y < cell.y ? Direction::north
                                                        : Direction::south)
                  .ok);
    }
    if (cell != positive_cells.back()) {
      REQUIRE(run.world.eat().ok);
    }
  }
  REQUIRE_FALSE(run.world.all_positive_items_eaten());
  run.enqueue(openai_tool_stream({
      {.id = "last-food", .name = "eat", .arguments = "{}"},
      {.id = "refused", .name = "move", .arguments = R"({"direction":"east"})"},
  }));
  run.enqueue(openai_text_stream("All food collected."));
  run.send();
  run.finish();

  REQUIRE(run.outcome->status == TurnStatus::completed);
  REQUIRE(run.outcome->tool_stats);
  CHECK(run.outcome->tool_stats->calls == 2);
  CHECK(run.outcome->tool_stats->rejected_calls == 1);
  CHECK(run.world.all_positive_items_eaten());
  CHECK(run.world.position() == positive_cells.back());
  REQUIRE(run.activities.size() == 1);
  CHECK(run.activities.front().kind == pigpen::core::ToolKind::eat);
  REQUIRE(run.calls.size() == 2);
  CHECK_FALSE(run.calls[0].is_error);
  CHECK(run.calls[1].is_error);
  CHECK(run.calls[1].result.text.find(
            "All positive-value items have been eaten") != std::string::npos);
  auto history = run.conversation.to_json();
  REQUIRE(history);
  CHECK(history->text.find("last-food") != std::string::npos);
  CHECK(history->text.find("refused") != std::string::npos);
}

TEST_CASE("harnesscpp transport rejects overlapping sends and delivers "
          "cancellation") {
  ScriptedWorld run;
  run.server.enqueue({.hold = true});
  run.send();
  REQUIRE(run.server.wait_for_request(1));
  CHECK_FALSE(run.transport.send("overlap", {}));
  REQUIRE(run.transport.cancel());
  run.finish();
  CHECK(run.outcome->status == TurnStatus::cancelled);
  CHECK_FALSE(run.outcome->attempts.has_value());
  CHECK_FALSE(run.outcome->tool_stats);
  CHECK(run.conversation.messages().empty());
  CHECK_FALSE(run.transport.cancel());
}

TEST_CASE("destroying the harnesscpp transport suppresses late delivery") {
  ScriptedWorld run;
  std::size_t completions{};
  auto transport = std::make_unique<pigpen::agent::HarnessTurnTransport>(
      run.harness, run.conversation);
  run.server.enqueue({.hold = true});
  REQUIRE(transport->send(
      "Continue.", {.on_finished = [&completions](auto) { ++completions; }}));
  REQUIRE(run.server.wait_for_request(1));
  transport.reset();
  run.server.release();
  pump_until(run.harness, [&run] { return !run.conversation.busy(); });
  CHECK(completions == 0);
  CHECK(run.conversation.messages().empty());
}

TEST_CASE("a turn with an undelivered terminal callback blocks the next "
          "send") {
  ScriptedWorld run;
  std::size_t completions{};
  const auto count = [&completions](auto) { ++completions; };
  auto transport = std::make_unique<pigpen::agent::HarnessTurnTransport>(
      run.harness, run.conversation);
  run.enqueue(openai_text_stream("First."));
  run.enqueue(openai_text_stream("Second."));
  REQUIRE(transport->send("One.", {.on_finished = count}));
  // harnesscpp ingests the terminal event and frees the conversation, but a
  // zero callback budget holds on_finished back.
  const auto idle = [&run] { return !run.conversation.busy(); };
  pump_until(run.harness, idle, {.max_callbacks = 0});
  CHECK_FALSE(transport->send("Two.", {.on_finished = count}));

  transport.reset();
  for (int pump = 0; pump < 20; ++pump) {
    run.harness.update();
    std::this_thread::sleep_for(1ms);
  }
  CHECK(completions == 0);
}

TEST_CASE("the provider sampling seed is sent only when configured") {
  const auto sent_seed = [](const std::optional<std::uint32_t> seed) {
    pigpen::core::Config config;
    config.sampling_seed = seed;
    ScriptedWorld run{config};
    run.enqueue(openai_text_stream("Seeded."));
    run.send();
    run.finish();
    REQUIRE(run.outcome->status == TurnStatus::completed);
    const auto requests = run.server.requests();
    REQUIRE(requests.size() == 1);
    return nlohmann::json::parse(requests.front().body);
  };

  const auto seeded = sent_seed(4'294'967'295U);
  CHECK(seeded.at("seed") == 4'294'967'295U);
  CHECK_FALSE(sent_seed(std::nullopt).contains("seed"));
}

TEST_CASE("provider failures keep harnesscpp's diagnostics and attempt count") {
  ScriptedWorld run;
  run.server.enqueue({.status = 503});
  run.enqueue(openai_text_stream("Recovered."));
  run.send();
  run.finish();
  REQUIRE(run.outcome->status == TurnStatus::completed);
  CHECK(run.outcome->attempts == 2);

  run.server.enqueue(
      {.status = 404,
       .body_chunks = {openai_error_body(404, "model_not_found")}});
  run.send();
  run.finish();
  CHECK(run.outcome->status == TurnStatus::error);
  CHECK(run.outcome->attempts == 1);
  CHECK(run.outcome->error ==
        "provider rejected the request (HTTP 404, openai:model_not_found)");
  CHECK_FALSE(run.outcome->tool_stats);
}

TEST_CASE("malformed streamed tool arguments report the stream diagnostic") {
  // A server that cuts a tool call off mid-JSON still answers HTTP 200. The
  // turn must name the bad arguments, not report a generic transport failure.
  ScriptedWorld run;
  run.enqueue(openai_tool_stream({
      {.id = "cut", .name = "move", .arguments = R"({"direction":"ea)"},
  }));
  run.send();
  run.finish();

  REQUIRE(run.outcome->status == TurnStatus::error);
  CHECK(run.outcome->error ==
        "OpenAI streamed tool arguments must be a JSON object: JSON text is "
        "not valid: unterminated string at line 1, column 14 (HTTP 200)");
  CHECK(run.outcome->error.find("response consumer rejected") ==
        std::string::npos);
  CHECK(run.activities.empty());
  CHECK(run.world.position() == (pigpen::world::Position{5, 5}));
  CHECK(run.conversation.messages().empty());
}

TEST_CASE("provider failure after a tool round keeps request identity and "
          "counts retries") {
  ScriptedWorld run;
  run.enqueue(openai_tool_stream({
      {.id = "executed",
       .name = "move",
       .arguments = R"({"direction":"east"})"},
  }));
  run.server.enqueue({.status = 503});
  run.server.enqueue(
      {.status = 404,
       .headers = {{"x-request-id", "req-followup"}},
       .body_chunks = {openai_error_body(404, "model_not_found")}});
  run.send();
  run.finish();

  REQUIRE(run.outcome->status == TurnStatus::error);
  CHECK(run.outcome->attempts == 3);
  CHECK(run.outcome->error ==
        "provider rejected the request (HTTP 404, openai:model_not_found, "
        "request req-followup)");
  CHECK_FALSE(run.outcome->tool_stats);
  CHECK(run.server.requests().size() == 3);
  REQUIRE(run.activities.size() == 1);
  CHECK(run.activities.front().call_id == "executed");
  CHECK(run.activities.front().result_dispatched);
  CHECK(run.world.position() == (pigpen::world::Position{6, 5}));
  CHECK(run.conversation.messages().empty());
}

TEST_CASE("top_p and reasoning_mode are forwarded to the provider request") {
  const auto send_with = [](pigpen::core::Config config) {
    ScriptedWorld run{config};
    run.enqueue(openai_text_stream("Configured."));
    run.send();
    run.finish();
    REQUIRE(run.outcome->status == TurnStatus::completed);
    const auto requests = run.server.requests();
    REQUIRE(requests.size() == 1);
    return nlohmann::json::parse(requests.front().body);
  };

  const auto defaults = send_with({});
  CHECK_FALSE(defaults.contains("top_p"));
  CHECK(defaults.at("reasoning_effort") == "none");
  CHECK(defaults.at("max_tokens") == 2'048);

  pigpen::core::Config custom;
  custom.top_p = 0.8;
  custom.max_output_tokens = 512;
  custom.reasoning_mode = pigpen::core::ReasoningMode::provider_default;
  const auto configured = send_with(custom);
  CHECK(configured.at("top_p") == 0.8);
  CHECK(configured.at("max_tokens") == 512);
  CHECK_FALSE(configured.contains("reasoning_effort"));
}

TEST_CASE("truncated harnesscpp completions recover cleanly without aborting") {
  ScriptedWorld run;
  auto truncated_text = [](const std::string &text) {
    auto body = openai_text_stream(text);
    const auto pos = body.find(R"("finish_reason":"stop")");
    REQUIRE(pos != std::string::npos);
    body.replace(pos, std::string{R"("finish_reason":"stop")"}.size(),
                 R"("finish_reason":"length")");
    return body;
  };

  run.enqueue(openai_tool_stream({
      {.id = "executed",
       .name = "move",
       .arguments = R"({"direction":"east"})"},
  }));
  run.enqueue(truncated_text("Moved east and started rambling"));
  run.send();
  run.finish();
  REQUIRE(run.outcome->status == TurnStatus::completed);
  CHECK(run.outcome->output_truncated);
  CHECK(run.outcome->error.empty());
  CHECK(run.outcome->attempts == 2);
  CHECK(run.world.position() == (pigpen::world::Position{6, 5}));
  REQUIRE(run.activities.size() == 1);

  run.enqueue(openai_text_stream("Recovered on next turn."));
  run.send();
  run.finish();
  REQUIRE(run.outcome->status == TurnStatus::completed);
  CHECK_FALSE(run.outcome->output_truncated);
}

TEST_CASE(
    "world side effects remain observable if harnesscpp cannot post a result") {
  ScriptedWorld run{{}, 1};
  run.enqueue(openai_tool_stream({
      {.id = "oversize",
       .name = "move",
       .arguments = R"({"direction":"east"})"},
  }));
  run.send();
  SECTION("terminal delivery flushes the pending action") {}
  SECTION("shutdown can flush before terminal delivery without duplication") {
    pump_until(
        run.harness,
        [&run] { return run.world.position() != pigpen::world::World::spawn; },
        {.max_callbacks = 1});
    REQUIRE_FALSE(run.outcome);
    REQUIRE(run.activities.empty());
    run.binding->flush_pending_activity();
    REQUIRE(run.activities.size() == 1);
  }
  run.finish();
  CHECK(run.outcome->status == TurnStatus::error);
  CHECK_FALSE(run.outcome->tool_stats);
  CHECK(run.calls.empty());
  CHECK(run.conversation.messages().empty());
  CHECK(run.world.position() == (pigpen::world::Position{6, 5}));
  REQUIRE(run.activities.size() == 1);
  CHECK(run.activities.front().call_id == "oversize");
  CHECK_FALSE(run.activities.front().result_dispatched);
  CHECK(run.activities.front().arguments_json == "null");
  CHECK(run.activities.front().result_json == "null");
  run.binding->flush_pending_activity();
  CHECK(run.activities.size() == 1);
}
