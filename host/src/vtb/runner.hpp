// vtb/runner.hpp - Runs a test plan against a device and records the results.
#pragma once

#include <map>
#include <ostream>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "vtb/device_client.hpp"
#include "vtb/plan.hpp"

namespace vtb {

enum class Verdict { Pass, Fail, Error, Skipped };
[[nodiscard]] std::string_view verdict_name(Verdict verdict);

/// One limit check from an `expect` or a timed `wait_*` step.
struct CheckRecord {
    int line = 0;
    std::string description;  // the plan line
    std::string measured;     // e.g. "25.03 °C"
    std::string limit;        // e.g. "20 .. 30 °C"
    bool passed = false;
};

/// What happened during a test, step by step.
struct LogRecord {
    double t_ms = 0.0;  // since the test started
    int line = 0;
    std::string text;
};

struct TestRecord {
    std::string name;
    int line = 0;
    Verdict verdict = Verdict::Pass;
    double duration_ms = 0.0;
    std::vector<CheckRecord> checks;
    std::vector<LogRecord> log;
    std::string error;  // why the test errored or was skipped
};

struct RunSummary {
    int total = 0;
    int passed = 0;
    int failed = 0;
    int errors = 0;
    int skipped = 0;
};

struct RunReport {
    std::string plan_name;
    std::string plan_source;
    std::string target;            // "127.0.0.1:5555"
    std::string firmware_version;  // from GET_INFO before the first test
    std::string runner_version;
    std::string started_at;        // ISO 8601, UTC
    double duration_ms = 0.0;
    std::vector<TestRecord> tests;
    LinkCounters link;

    [[nodiscard]] RunSummary summary() const;
    [[nodiscard]] bool all_passed() const;
};

// ---- Measurements and limit checks --------------------------------------------------

/// A number with a unit, or a name such as a status.
struct Measurement {
    std::variant<double, std::string> value;
    std::string unit;

    [[nodiscard]] std::string to_string() const;
};

using Measurements = std::map<std::string, Measurement, std::less<>>;
using Variables = std::map<std::string, double, std::less<>>;

/// A plan that parsed but cannot be evaluated (e.g. a name compared with a number).
class PlanRuntimeError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct CheckOutcome {
    bool passed = false;
    std::string measured;
    std::string limit;
};

/// Evaluates an `expect` step. Throws PlanRuntimeError on a type mismatch.
[[nodiscard]] CheckOutcome evaluate(const plan::Expect& expect, const Measurements& measurements,
                                    const Variables& variables);

/// At most 3 decimals and no trailing zeros, e.g. "25", "25.031", "-0.5".
[[nodiscard]] std::string format_number(double value);

// ---- Running ----------------------------------------------------------------------------------

struct RunOptions {
    std::string filter;            // run only tests whose name contains this text
    bool stop_on_failure = false;  // skip the remaining tests after the first failure
    std::ostream* console = nullptr;
    std::string target;            // for the report
};

/// Runs every (selected) test of `plan` in order.
///
/// - A failed `expect` marks the test FAIL and carries on, so every
///   measurement still lands in the report.
/// - A failed `wait_*` marks it FAIL and stops, since later steps depend on it.
/// - A timeout, NACK or closed link marks it ERROR and stops.
/// After a test that didn't pass, faults are cleared and streaming stopped
/// so the next test starts clean.
[[nodiscard]] RunReport run_plan(const plan::Plan& plan, DeviceClient& device, const RunOptions& options);

}  // namespace vtb
