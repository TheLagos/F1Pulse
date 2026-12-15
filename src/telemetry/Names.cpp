#include "telemetry/Telemetry.hpp"

#include <utility>

namespace f1_pulse::telemetry
{
auto to_string(ErrorCode code) -> std::string_view
{
    switch (code)
    {
    case ErrorCode::InvalidRoot:
        return "InvalidRoot";
    case ErrorCode::UnsupportedSession:
        return "UnsupportedSession";
    case ErrorCode::InvalidSelection:
        return "InvalidSelection";
    case ErrorCode::UnknownDriver:
        return "UnknownDriver";
    case ErrorCode::UnknownLap:
        return "UnknownLap";
    case ErrorCode::UnsafePath:
        return "UnsafePath";
    case ErrorCode::MissingFile:
        return "MissingFile";
    case ErrorCode::UnreadableFile:
        return "UnreadableFile";
    case ErrorCode::FileTooLarge:
        return "FileTooLarge";
    case ErrorCode::InvalidJson:
        return "InvalidJson";
    case ErrorCode::InvalidSchema:
        return "InvalidSchema";
    case ErrorCode::DuplicateKey:
        return "DuplicateKey";
    case ErrorCode::TooManyRows:
        return "TooManyRows";
    case ErrorCode::TooManySamples:
        return "TooManySamples";
    case ErrorCode::NoLapData:
        return "NoLapData";
    case ErrorCode::MismatchedInputs:
        return "MismatchedInputs";
    }
    std::unreachable();
}

auto to_string(DiagnosticCode code) -> std::string_view
{
    switch (code)
    {
    case DiagnosticCode::MissingDriverRow:
        return "MissingDriverRow";
    case DiagnosticCode::ExtraDriverRow:
        return "ExtraDriverRow";
    case DiagnosticCode::InvalidDriverRow:
        return "InvalidDriverRow";
    case DiagnosticCode::DuplicateDriverRow:
        return "DuplicateDriverRow";
    case DiagnosticCode::TimingMismatch:
        return "TimingMismatch";
    case DiagnosticCode::InvalidTime:
        return "InvalidTime";
    case DiagnosticCode::InvalidDistance:
        return "InvalidDistance";
    case DiagnosticCode::InvalidSpeed:
        return "InvalidSpeed";
    case DiagnosticCode::InvalidThrottle:
        return "InvalidThrottle";
    case DiagnosticCode::InvalidBrake:
        return "InvalidBrake";
    case DiagnosticCode::SamplingGap:
        return "SamplingGap";
    case DiagnosticCode::InsufficientSamples:
        return "InsufficientSamples";
    case DiagnosticCode::InsufficientCoverage:
        return "InsufficientCoverage";
    case DiagnosticCode::NegativeDistance:
        return "NegativeDistance";
    case DiagnosticCode::RepeatedDistance:
        return "RepeatedDistance";
    case DiagnosticCode::DecreasingDistance:
        return "DecreasingDistance";
    case DiagnosticCode::MissingSector:
        return "MissingSector";
    case DiagnosticCode::TraceDurationMismatch:
        return "TraceDurationMismatch";
    case DiagnosticCode::FirstLapAnomaly:
        return "FirstLapAnomaly";
    case DiagnosticCode::MalformedValue:
        return "MalformedValue";
    }
    std::unreachable();
}
} // namespace f1_pulse::telemetry
