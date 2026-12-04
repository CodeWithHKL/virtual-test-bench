// vtb/report_junit.cpp - JUnit XML report for CI.
#include <cmath>
#include <format>

#include "vtb/report.hpp"

namespace vtb {
namespace {

std::string seconds(double ms) { return std::format("{:.3f}", ms / 1000.0); }

}  // namespace

std::string xml_escape(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&#39;"; break;
        default: out += c;
        }
    }
    return out;
}

void write_junit(const RunReport& report, std::ostream& out)
{
    const RunSummary s = report.summary();
    out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    out << std::format("<testsuites name=\"{}\" tests=\"{}\" failures=\"{}\" errors=\"{}\" skipped=\"{}\" time=\"{}\">\n",
                       xml_escape(report.plan_name), s.total, s.failed, s.errors, s.skipped,
                       seconds(report.duration_ms));
    out << std::format("  <testsuite name=\"{}\" tests=\"{}\" failures=\"{}\" errors=\"{}\" skipped=\"{}\" "
                       "time=\"{}\" timestamp=\"{}\">\n",
                       xml_escape(report.plan_name), s.total, s.failed, s.errors, s.skipped,
                       seconds(report.duration_ms), xml_escape(report.started_at));
    out << "    <properties>\n";
    out << std::format("      <property name=\"target\" value=\"{}\"/>\n", xml_escape(report.target));
    out << std::format("      <property name=\"firmware_version\" value=\"{}\"/>\n",
                       xml_escape(report.firmware_version));
    out << "    </properties>\n";

    for (const TestRecord& t : report.tests) {
        out << std::format("    <testcase classname=\"{}\" name=\"{}\" time=\"{}\"", xml_escape(report.plan_source),
                           xml_escape(t.name), seconds(t.duration_ms));
        if (t.verdict == Verdict::Pass) {
            out << "/>\n";
            continue;
        }
        out << ">\n";
        switch (t.verdict) {
        case Verdict::Fail:
            for (const CheckRecord& c : t.checks) {
                if (!c.passed) {
                    out << std::format("      <failure message=\"line {}: {}\">measured {}, limit {}</failure>\n",
                                       c.line, xml_escape(c.description), xml_escape(c.measured),
                                       xml_escape(c.limit));
                }
            }
            break;
        case Verdict::Error:
            out << std::format("      <error message=\"{}\"/>\n", xml_escape(t.error));
            break;
        case Verdict::Skipped:
            out << std::format("      <skipped message=\"{}\"/>\n", xml_escape(t.error));
            break;
        case Verdict::Pass:
            break;
        }
        out << "    </testcase>\n";
    }
    out << "  </testsuite>\n</testsuites>\n";
}

}  // namespace vtb
