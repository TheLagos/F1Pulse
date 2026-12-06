#pragma once

#include "ai/IAIEngine.hpp"

#include <streambuf>

namespace f1_pulse::cli::test
{
class FakeEngine final : public ai::IAIEngine
{
  public:
    auto init(const ai::EngineConfig& config) -> std::expected<void, ai::EngineError> override
    {
        ++calls;
        received = config;
        return std::unexpected(ai::EngineError{ai::EngineErrorCode::ContextCreationFailed, "fixture init error"});
    }

    auto embed(std::string_view) -> std::expected<std::vector<float>, ai::EngineError> override
    {
        return std::unexpected(ai::EngineError{ai::EngineErrorCode::NotInitialized, "fixture"});
    }

    auto infer(std::string_view, const ai::CallbackFunction&, std::stop_token, const ai::SamplingParams&)
        -> void override
    {
    }

    auto is_ready() const noexcept -> bool override
    {
        return false;
    }

    int calls{};
    ai::EngineConfig received;
};

class NoReadBuffer final : public std::streambuf
{
  public:
    bool read{};

  private:
    auto underflow() -> int_type override
    {
        read = true;
        return traits_type::eof();
    }
};
} // namespace f1_pulse::cli::test
