// vtb/plan.hpp - Test plans as data.
//
// A plan file (*.vtp) holds tests made of steps, for example
//
//   plan "Sensor node smoke test"
//
//   test "Stuck temperature sensor is detected"
//       fault temperature stuck
//       wait_status temperature STUCK within 3500ms
//       expect temperature.detect_ms between 1500 and 3000
//       fault temperature none
//
// See docs/test-plans.md. Each step is one struct below, held in a
// std::variant and run with std::visit.
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace vtb::plan {

using Millis = std::chrono::milliseconds;

// ---- Steps ------------------------------------------------------------------------
struct Ping { std::string payload; };
struct Info {};
struct ReadSensor { std::uint8_t sensor = 0; };
struct Stats {};
struct SetFault {
    std::uint8_t sensor = 0;
    std::uint8_t mode = 0;
    double param = 0.0;  // in the sensor's display unit (°C, %RH, V)
};
struct Hang {};
struct Crash {};
struct Stream { Millis period{0}; };  // 0 = stop
struct CollectTelemetry { Millis duration{0}; };
struct Wait { Millis duration{0}; };
struct WaitStatus {
    std::uint8_t sensor = 0;
    std::uint8_t status = 0;
    Millis within{0};
};
struct WaitReboot { Millis within{0}; };
struct WaitDisconnect { Millis within{0}; };
struct Reset {};
struct Send {
    std::uint8_t type = 0;
    std::vector<std::uint8_t> payload;
};

enum class LinkFault { CrcError, TruncatedFrame, LengthError };
struct Inject { LinkFault fault = LinkFault::CrcError; };

enum class Op { Eq, Ne, Lt, Le, Gt, Ge, Between };

/// A number (25.5), a name (OK, watchdog) or a saved variable with an
/// optional offset (boots_before + 1).
struct Operand {
    enum class Kind { Number, Symbol, Variable };
    Kind kind = Kind::Number;
    double number = 0.0;  // the number, or the offset of a Variable
    std::string name;     // the symbol, or the variable name
};

struct Expect {
    std::string measurement;
    Op op = Op::Eq;
    Operand value;
    Operand upper;  // Between only
};

struct Save {
    std::string measurement;
    std::string variable;
};

using Action = std::variant<Ping, Info, ReadSensor, Stats, SetFault, Hang, Crash, Stream, CollectTelemetry, Wait,
                            WaitStatus, WaitReboot, WaitDisconnect, Reset, Send, Inject, Expect, Save>;

struct Step {
    int line = 0;
    std::string text;  // the source line, for reports
    Action action;
};

struct TestCase {
    std::string name;
    int line = 0;
    std::vector<Step> steps;
};

struct Settings {
    Millis response_timeout{500};
    int retries = 2;
};

struct Plan {
    std::string name;
    std::string source;  // file name, for messages
    Settings settings;
    std::vector<TestCase> tests;
};

/// A mistake in a plan file, with its line number.
class PlanError : public std::runtime_error {
public:
    PlanError(const std::string& source, int line, const std::string& message);
    [[nodiscard]] int line() const noexcept { return line_; }

private:
    int line_;
};

/// Parses plan text. Throws PlanError with the line of the first mistake.
[[nodiscard]] Plan parse(std::string_view text, const std::string& source_name = "<plan>");

/// Reads and parses a plan file.
[[nodiscard]] Plan load(const std::filesystem::path& path);

/// Names of the measurements a step records, e.g. "info.boot_count".
/// `expect` and `save` may only use names recorded by an earlier step of the same test.
[[nodiscard]] std::vector<std::string> produced_measurements(const Action& action);

/// Every measurement name the language knows.
[[nodiscard]] const std::vector<std::string>& all_measurements();

[[nodiscard]] std::string_view op_symbol(Op op);
[[nodiscard]] std::string_view link_fault_name(LinkFault fault);

}  // namespace vtb::plan
