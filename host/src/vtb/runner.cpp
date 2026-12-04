// vtb/runner.cpp - Executes plan steps against the device.
#include "vtb/runner.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <thread>

#include "vtb/errors.hpp"
#include "vtb/messages.hpp"
#include "vtb/protocol.h"

namespace vtb {
namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

double ms_since(Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

std::string iso8601_now()
{
    return std::format("{:%FT%TZ}", std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
}

bool approx_equal(double a, double b)
{
    return std::abs(a - b) <= 1e-9 * std::max({1.0, std::abs(a), std::abs(b)});
}

std::string with_unit(std::string text, std::string_view unit)
{
    if (!unit.empty()) {
        text += ' ';
        text += unit;
    }
    return text;
}

/// Thrown when a `wait_*` check fails, since later steps depend on it.
struct TestAborted {};

/// Runs one test's steps and records them in a TestRecord.
class TestExecutor {
public:
    TestExecutor(DeviceClient& device, const plan::Settings& settings, TestRecord& record)
        : device_(device), options_{settings.response_timeout, settings.retries}, record_(record),
          start_(Clock::now())
    {
    }

    void execute(const plan::Step& step)
    {
        step_ = &step;
        std::visit([this](const auto& action) { run(action); }, step.action);

        // The parser trusts produced_measurements(), so check the step kept that promise.
        for (const std::string& name : plan::produced_measurements(step.action)) {
            if (!measurements_.contains(name)) {
                throw std::logic_error(std::format("runner bug: the step did not record '{}'", name));
            }
        }
    }

    [[nodiscard]] int current_line() const { return step_ != nullptr ? step_->line : record_.line; }
    [[nodiscard]] double elapsed_ms() const { return ms_since(start_); }

private:
    // ---- One overload per step type ---------------------------------------------------
    void run(const plan::Ping& s)
    {
        const std::vector<std::uint8_t> payload(s.payload.begin(), s.payload.end());
        const auto t0 = Clock::now();
        device_.ping(payload, options_);
        const double rtt = std::round(ms_since(t0));  // sub-ms digits are noise
        set_number("ping.rtt_ms", rtt, "ms");
        log(std::format("ping echoed {} bytes in {} ms", payload.size(), format_number(rtt)));
    }

    void run(const plan::Info&)
    {
        const DeviceInfo info = device_.info(options_);
        store_info(info);
        log(std::format("firmware {}, boot #{}, last reset: {}, up {} ms", info.firmware_version(), info.boot_count,
                        reset_reason_name(info.reset_reason), info.uptime_ms));
    }

    void run(const plan::ReadSensor& s)
    {
        const Reading r = read(s.sensor);
        log(describe(r));
    }

    void run(const plan::Stats&)
    {
        const Stats st = device_.stats(options_);
        set_number("stats.rx_frames", st.rx_frames);
        set_number("stats.rx_crc_errors", st.rx_crc_errors);
        set_number("stats.rx_len_errors", st.rx_len_errors);
        set_number("stats.rx_timeouts", st.rx_timeouts);
        set_number("stats.rx_overflows", st.rx_overflows);
        set_number("stats.tx_frames", st.tx_frames);
        set_number("stats.nacks", st.nacks);
        set_number("stats.sensor_samples", st.sensor_samples);
        set_number("stats.stack_free_sensor", st.stack_free_sensor, "words");
        set_number("stats.stack_free_comm", st.stack_free_comm, "words");
        set_number("stats.stack_free_supervisor", st.stack_free_supervisor, "words");
        log(std::format("stats: {} frames in, {} CRC / {} length errors, {} timeouts, {} overflows, {} NACKs; "
                        "free stack {}/{}/{} words",
                        st.rx_frames, st.rx_crc_errors, st.rx_len_errors, st.rx_timeouts, st.rx_overflows, st.nacks,
                        st.stack_free_sensor, st.stack_free_comm, st.stack_free_supervisor));
    }

    void run(const plan::SetFault& s)
    {
        const auto param = static_cast<std::int32_t>(std::llround(s.param * kMilliPerUnit));
        device_.set_fault(s.sensor, s.mode, param, options_);
        std::string text = std::format("fault injected: {} {}", sensor_name(s.sensor), fault_mode_name(s.mode));
        if (s.mode == VTB_FAULT_NOISY || s.mode == VTB_FAULT_FORCED_VALUE || s.mode == VTB_FAULT_DRIFT) {
            text += ' ' + with_unit(format_number(s.param), sensor_unit(s.sensor));
        }
        log(text);
    }

    void run(const plan::Hang&)
    {
        device_.set_fault(VTB_FAULT_TARGET_SYSTEM, VTB_FAULT_HANG_TASK, 0, options_);
        log("system fault injected: sensor task hangs");
    }

    void run(const plan::Crash&)
    {
        device_.set_fault(VTB_FAULT_TARGET_SYSTEM, VTB_FAULT_CRASH, 0, options_);
        log("system fault injected: crash (undefined instruction)");
    }

    void run(const plan::Stream& s)
    {
        device_.stream(static_cast<std::uint16_t>(s.period.count()), options_);
        log(s.period.count() == 0 ? std::string("telemetry stream stopped")
                                  : std::format("telemetry stream started, every {} ms", s.period.count()));
    }

    void run(const plan::CollectTelemetry& s)
    {
        device_.clear_telemetry();
        std::vector<Telemetry> frames;
        const auto deadline = Clock::now() + s.duration;
        for (auto now = Clock::now(); now < deadline; now = Clock::now()) {
            if (auto t = device_.next_telemetry(std::chrono::duration_cast<milliseconds>(deadline - now))) {
                frames.push_back(*t);
            } else if (!device_.is_open()) {
                throw LinkClosedError("device link closed while collecting telemetry");
            }
        }

        double min_gap = 0.0;
        double max_gap = 0.0;
        for (std::size_t i = 1; i < frames.size(); ++i) {
            const double gap = frames[i].timestamp_ms - frames[i - 1].timestamp_ms;
            min_gap = i == 1 ? gap : std::min(min_gap, gap);
            max_gap = std::max(max_gap, gap);
        }
        std::size_t not_ok = 0;
        for (const Telemetry& t : frames) {
            not_ok += static_cast<std::size_t>(
                std::ranges::count_if(t.sensors, [](const TelemetryEntry& e) { return e.status != VTB_STATUS_OK; }));
        }
        set_number("telemetry.count", static_cast<double>(frames.size()));
        set_number("telemetry.min_gap_ms", min_gap, "ms");
        set_number("telemetry.max_gap_ms", max_gap, "ms");
        set_number("telemetry.not_ok", static_cast<double>(not_ok));
        log(std::format("{} telemetry frames in {} ms (gaps {} to {} ms, {} non-OK readings)", frames.size(),
                        s.duration.count(), format_number(min_gap), format_number(max_gap), not_ok));
    }

    void run(const plan::Wait& s)
    {
        std::this_thread::sleep_for(s.duration);
        log(std::format("waited {} ms", s.duration.count()));
    }

    void run(const plan::WaitStatus& s)
    {
        const auto t0 = Clock::now();
        const auto deadline = t0 + s.within;
        Reading r = read(s.sensor);
        while (r.status != s.status && Clock::now() < deadline) {
            std::this_thread::sleep_for(milliseconds{50});
            r = read(s.sensor);
        }
        const double elapsed = std::round(ms_since(t0));
        set_number(sensor_name(s.sensor) + ".detect_ms", elapsed, "ms");
        log(describe(r));
        check(r.status == s.status, std::format("{} after {} ms", status_name(r.status), format_number(elapsed)),
              std::format("{} within {} ms", status_name(s.status), s.within.count()), true);
    }

    void run(const plan::WaitReboot& s)
    {
        const auto boots_before = static_cast<std::uint32_t>(number("info.boot_count"));
        const auto t0 = Clock::now();
        const auto deadline = t0 + s.within;
        const RequestOptions poll{milliseconds{200}, 0};
        int missed = 0;
        std::optional<DeviceInfo> after;
        while (!after && Clock::now() < deadline) {
            try {
                const DeviceInfo info = device_.info(poll);
                if (info.boot_count != boots_before) {
                    after = info;
                } else {
                    std::this_thread::sleep_for(milliseconds{50});
                }
            } catch (const TimeoutError&) {
                ++missed;  // expected while the device hangs or reboots
            }
        }
        const double elapsed = std::round(ms_since(t0));
        set_number("reboot.time_ms", elapsed, "ms");
        set_number("reboot.missed_polls", missed);
        if (after) {
            store_info(*after);
            log(std::format("device rebooted: boot #{}, last reset: {} ({} polls unanswered)", after->boot_count,
                            reset_reason_name(after->reset_reason), missed));
        }
        check(after.has_value(),
              after ? std::format("rebooted after {} ms", format_number(elapsed))
                    : std::format("no reboot after {} ms", format_number(elapsed)),
              std::format("reboot within {} ms", s.within.count()), true);
    }

    void run(const plan::WaitDisconnect& s)
    {
        const auto t0 = Clock::now();
        const bool closed = device_.wait_disconnected(s.within);
        const double elapsed = std::round(ms_since(t0));
        set_number("disconnect.time_ms", elapsed, "ms");
        check(closed,
              closed ? std::format("link closed after {} ms", format_number(elapsed))
                     : std::format("link still open after {} ms", format_number(elapsed)),
              std::format("closed within {} ms", s.within.count()), true);
    }

    void run(const plan::Reset&)
    {
        device_.reset(options_.timeout);
        log("software reset requested");
    }

    void run(const plan::Send& s)
    {
        const Reply reply = device_.transact(s.type, s.payload, options_);
        set_symbol("reply.kind", reply.nack ? "NACK" : "RESPONSE");
        set_symbol("reply.nack", reply.nack ? nack_name(reply.nack_code) : "none");
        set_number("reply.length", static_cast<double>(reply.payload.size()), "bytes");
        log(std::format("sent {} [{}]: {}", message_type_name(s.type), to_hex(s.payload),
                        reply.nack ? "NACK " + nack_name(reply.nack_code)
                                   : std::format("response with {} bytes", reply.payload.size())));
    }

    void run(const plan::Inject& s)
    {
        std::vector<std::uint8_t> bytes;
        milliseconds window{200};
        switch (s.fault) {
        case plan::LinkFault::CrcError:
            // A PING with a broken CRC, which the device must drop silently.
            bytes = encode(Frame{VTB_MSG_PING, device_.allocate_seq(), {'x'}});
            bytes.back() = static_cast<std::uint8_t>(bytes.back() ^ 0xFFu);
            window = milliseconds{300};
            break;
        case plan::LinkFault::TruncatedFrame:
            // A frame that stops halfway, which the device must time out.
            bytes = {VTB_SOF, 5, VTB_MSG_PING};
            break;
        case plan::LinkFault::LengthError:
            // LEN over the maximum, rejected without waiting for 200 bytes.
            bytes = {VTB_SOF, 200};
            break;
        }
        device_.discard_responses();
        device_.send_raw(bytes);
        const std::size_t replies = device_.count_responses(window);
        set_number("inject.replies", static_cast<double>(replies));
        log(std::format("injected {}: sent [{}], {} replies within {} ms", plan::link_fault_name(s.fault),
                        to_hex(bytes), replies, window.count()));
    }

    void run(const plan::Expect& s)
    {
        const CheckOutcome outcome = evaluate(s, measurements_, variables_);
        check(outcome.passed, outcome.measured, outcome.limit, false);
    }

    void run(const plan::Save& s)
    {
        variables_[s.variable] = number(s.measurement);
        log(std::format("saved {} = {} as '{}'", s.measurement, format_number(variables_[s.variable]), s.variable));
    }

    // ---- Helpers -------------------------------------------------------------------------
    Reading read(std::uint8_t sensor)
    {
        const Reading r = device_.read_sensor(sensor, options_);
        if (r.sensor != sensor) {
            throw ProtocolError(std::format("asked for sensor {}, the device answered for sensor {}", sensor,
                                            r.sensor));
        }
        const std::string name = sensor_name(sensor);
        set_symbol(name + ".status", status_name(r.status));
        set_number(name + ".value", r.value_milli / kMilliPerUnit, std::string(sensor_unit(sensor)));
        set_number(name + ".samples", r.sample_count);
        return r;
    }

    static std::string describe(const Reading& r)
    {
        return std::format("{} = {} [{}], sample #{}", sensor_name(r.sensor),
                           with_unit(format_number(r.value_milli / kMilliPerUnit), sensor_unit(r.sensor)),
                           status_name(r.status), r.sample_count);
    }

    void store_info(const DeviceInfo& info)
    {
        set_number("info.protocol_version", info.protocol_version);
        set_symbol("info.firmware", info.firmware_version());
        set_number("info.sensor_count", info.sensor_count);
        set_symbol("info.reset_reason", reset_reason_name(info.reset_reason));
        set_number("info.boot_count", info.boot_count);
        set_number("info.uptime_ms", info.uptime_ms, "ms");
    }

    double number(const std::string& name) const
    {
        const auto it = measurements_.find(name);
        if (it == measurements_.end()) {
            throw PlanRuntimeError(std::format("'{}' has not been measured in this test", name));
        }
        const double* value = std::get_if<double>(&it->second.value);
        if (value == nullptr) {
            throw PlanRuntimeError(std::format("'{}' is a name ({}), not a number", name, it->second.to_string()));
        }
        return *value;
    }

    void set_number(const std::string& name, double value, std::string unit = {})
    {
        measurements_[name] = Measurement{value, std::move(unit)};
    }

    void set_symbol(const std::string& name, std::string value) { measurements_[name] = Measurement{std::move(value), {}}; }

    void log(std::string text) { record_.log.push_back({elapsed_ms(), current_line(), std::move(text)}); }

    void check(bool passed, std::string measured, std::string limit, bool fatal)
    {
        record_.checks.push_back({step_->line, step_->text, std::move(measured), std::move(limit), passed});
        if (!passed && fatal) {
            throw TestAborted{};
        }
    }

    DeviceClient& device_;
    RequestOptions options_;
    TestRecord& record_;
    Clock::time_point start_;
    const plan::Step* step_ = nullptr;
    Measurements measurements_;
    Variables variables_;
};

/// Undoes injected faults after a failed test so the next one starts clean.
void restore_known_state(DeviceClient& device, TestRecord& record, double t_ms)
{
    if (!device.is_open()) {
        return;
    }
    const RequestOptions quick{milliseconds{300}, 1};
    try {
        device.stream(0, quick);
        for (const SensorSpec& s : kSensors) {
            device.set_fault(s.id, VTB_FAULT_NONE, 0, quick);
        }
        record.log.push_back({t_ms, 0, "cleanup: sensor faults cleared, telemetry stopped"});
    } catch (const DeviceError& e) {
        record.log.push_back({t_ms, 0, std::format("cleanup failed: {}", e.what())});
    }
}

void run_test(const plan::TestCase& test, const plan::Settings& settings, DeviceClient& device, TestRecord& record)
{
    TestExecutor executor(device, settings, record);
    try {
        for (const plan::Step& step : test.steps) {
            executor.execute(step);
        }
    } catch (const TestAborted&) {
        // The failed check is already recorded.
    } catch (const std::exception& e) {
        record.verdict = Verdict::Error;
        record.error = std::format("line {}: {}", executor.current_line(), e.what());
    }

    if (record.verdict != Verdict::Error) {
        const bool any_failed = std::ranges::any_of(record.checks, [](const CheckRecord& c) { return !c.passed; });
        record.verdict = any_failed ? Verdict::Fail : Verdict::Pass;
    }
    record.duration_ms = executor.elapsed_ms();
    if (record.verdict != Verdict::Pass) {
        restore_known_state(device, record, executor.elapsed_ms());
    }
}

void print_result(std::ostream& out, const TestRecord& r)
{
    switch (r.verdict) {
    case Verdict::Pass:
        out << std::format("[       OK ] {} ({} ms)\n", r.name, std::llround(r.duration_ms));
        break;
    case Verdict::Fail:
        for (const CheckRecord& c : r.checks) {
            if (!c.passed) {
                out << std::format("    line {}: {}\n        measured {}, limit {}\n", c.line, c.description,
                                   c.measured, c.limit);
            }
        }
        out << std::format("[  FAILED  ] {} ({} ms)\n", r.name, std::llround(r.duration_ms));
        break;
    case Verdict::Error:
        out << std::format("    {}\n[  ERROR   ] {} ({} ms)\n", r.error, r.name, std::llround(r.duration_ms));
        break;
    case Verdict::Skipped:
        out << std::format("[ SKIPPED  ] {}: {}\n", r.name, r.error);
        break;
    }
    out.flush();
}

}  // namespace

std::string_view verdict_name(Verdict verdict)
{
    switch (verdict) {
    case Verdict::Pass: return "PASS";
    case Verdict::Fail: return "FAIL";
    case Verdict::Error: return "ERROR";
    case Verdict::Skipped: return "SKIPPED";
    }
    return "?";
}

RunSummary RunReport::summary() const
{
    RunSummary s;
    for (const TestRecord& t : tests) {
        ++s.total;
        switch (t.verdict) {
        case Verdict::Pass: ++s.passed; break;
        case Verdict::Fail: ++s.failed; break;
        case Verdict::Error: ++s.errors; break;
        case Verdict::Skipped: ++s.skipped; break;
        }
    }
    return s;
}

bool RunReport::all_passed() const
{
    const RunSummary s = summary();
    return s.total > 0 && s.passed == s.total;
}

std::string Measurement::to_string() const
{
    if (const double* number = std::get_if<double>(&value)) {
        return with_unit(format_number(*number), unit);
    }
    return std::get<std::string>(value);
}

std::string format_number(double value)
{
    if (std::isfinite(value) && std::trunc(value) == value && std::abs(value) < 1e15) {
        return std::format("{}", static_cast<long long>(value));
    }
    std::string text = std::format("{:.3f}", value);
    while (text.ends_with('0')) {
        text.pop_back();
    }
    if (text.ends_with('.')) {
        text.pop_back();
    }
    return text == "-0" ? "0" : text;
}

CheckOutcome evaluate(const plan::Expect& expect, const Measurements& measurements, const Variables& variables)
{
    using plan::Op;
    using Kind = plan::Operand::Kind;

    const auto it = measurements.find(expect.measurement);
    if (it == measurements.end()) {
        throw PlanRuntimeError(std::format("'{}' has not been measured in this test", expect.measurement));
    }
    const Measurement& measured = it->second;
    CheckOutcome out;
    out.measured = measured.to_string();

    // Names only support == and != and ignore case.
    if (const auto* symbol = std::get_if<std::string>(&measured.value)) {
        if (expect.op != Op::Eq && expect.op != Op::Ne) {
            throw PlanRuntimeError(std::format("'{}' is a name ({}): compare it with == or !=", expect.measurement,
                                               *symbol));
        }
        if (expect.value.kind != Kind::Symbol) {
            throw PlanRuntimeError(std::format("'{}' is a name ({}), but it is compared with a number",
                                               expect.measurement, *symbol));
        }
        const bool equal = iequals(*symbol, expect.value.name);
        out.passed = expect.op == Op::Eq ? equal : !equal;
        out.limit = std::format("{} {}", plan::op_symbol(expect.op), expect.value.name);
        return out;
    }

    const double x = std::get<double>(measured.value);
    const auto resolve = [&](const plan::Operand& o) -> double {
        switch (o.kind) {
        case Kind::Number:
            return o.number;
        case Kind::Variable: {
            const auto var = variables.find(o.name);
            if (var == variables.end()) {
                throw PlanRuntimeError(std::format("variable '{}' has no value", o.name));
            }
            return var->second + o.number;
        }
        case Kind::Symbol:
            break;
        }
        throw PlanRuntimeError(std::format("'{}' is a number ({}), but it is compared with the name '{}'",
                                           expect.measurement, out.measured, o.name));
    };
    const auto show = [&](const plan::Operand& o, double v) {
        if (o.kind != Kind::Variable) {
            return format_number(v);
        }
        if (o.number == 0.0) {
            return std::format("{} ({})", format_number(v), o.name);
        }
        return std::format("{} ({} {} {})", format_number(v), o.name, o.number < 0 ? '-' : '+',
                           format_number(std::abs(o.number)));
    };

    const double v = resolve(expect.value);
    switch (expect.op) {
    case Op::Eq: out.passed = approx_equal(x, v); break;
    case Op::Ne: out.passed = !approx_equal(x, v); break;
    case Op::Lt: out.passed = x < v; break;
    case Op::Le: out.passed = x <= v || approx_equal(x, v); break;
    case Op::Gt: out.passed = x > v; break;
    case Op::Ge: out.passed = x >= v || approx_equal(x, v); break;
    case Op::Between: {
        const double hi = resolve(expect.upper);
        out.passed = (x >= v || approx_equal(x, v)) && (x <= hi || approx_equal(x, hi));
        out.limit = with_unit(std::format("{} .. {}", show(expect.value, v), show(expect.upper, hi)), measured.unit);
        return out;
    }
    }
    out.limit = with_unit(std::format("{} {}", plan::op_symbol(expect.op), show(expect.value, v)), measured.unit);
    return out;
}

RunReport run_plan(const plan::Plan& plan, DeviceClient& device, const RunOptions& options)
{
    RunReport report;
    report.plan_name = plan.name;
    report.plan_source = plan.source;
    report.target = options.target;
    report.runner_version = VTB_HOST_VERSION;
    report.started_at = iso8601_now();
    const auto run_start = Clock::now();

    // QEMU may have only just started, so allow extra retries.
    report.firmware_version = device.info(RequestOptions{milliseconds{300}, 16}).firmware_version();

    std::ostream* out = options.console;
    std::vector<const plan::TestCase*> selected;
    for (const plan::TestCase& test : plan.tests) {
        if (options.filter.empty() || test.name.find(options.filter) != std::string::npos) {
            selected.push_back(&test);
        }
    }
    if (out != nullptr) {
        *out << std::format("[==========] {} test(s) from plan \"{}\", device {} running firmware {}\n",
                            selected.size(), plan.name, options.target, report.firmware_version);
    }

    bool stop = false;
    for (const plan::TestCase* test : selected) {
        TestRecord record;
        record.name = test->name;
        record.line = test->line;
        if (stop) {
            record.verdict = Verdict::Skipped;
            record.error = "skipped after an earlier failure (--stop-on-failure)";
        } else if (!device.is_open()) {
            record.verdict = Verdict::Skipped;
            record.error = "device link is closed";
        } else {
            if (out != nullptr) {
                *out << std::format("[ RUN      ] {}\n", test->name) << std::flush;
            }
            run_test(*test, plan.settings, device, record);
            stop = options.stop_on_failure && record.verdict != Verdict::Pass;
        }
        if (out != nullptr) {
            print_result(*out, record);
        }
        report.tests.push_back(std::move(record));
    }

    report.duration_ms = ms_since(run_start);
    report.link = device.counters();
    return report;
}

}  // namespace vtb
