// vtb/report_html.cpp - Self-contained HTML report (inline CSS, no scripts).
#include <cmath>
#include <format>

#include "vtb/report.hpp"

namespace vtb {
namespace {

constexpr std::string_view kStyle = R"css(
:root { --pass:#1a7f37; --fail:#cf222e; --error:#9a6700; --skip:#6e7781; --line:#d0d7de; --muted:#57606a; }
* { box-sizing: border-box; }
body { font: 14px/1.5 system-ui, -apple-system, "Segoe UI", Roboto, sans-serif; color:#1f2328; margin:0; background:#f6f8fa; }
main { max-width: 1100px; margin: 0 auto; padding: 32px 24px 64px; }
h1 { font-size: 22px; margin: 0 0 4px; }
.meta { color: var(--muted); margin-bottom: 24px; }
.meta code { background:#eaeef2; padding: 1px 5px; border-radius: 4px; }
.cards { display: grid; grid-template-columns: repeat(auto-fit, minmax(130px, 1fr)); gap: 12px; margin-bottom: 24px; }
.card { background:#fff; border:1px solid var(--line); border-radius: 8px; padding: 12px 16px; }
.card .n { font-size: 26px; font-weight: 600; }
.card .l { color: var(--muted); font-size: 12px; text-transform: uppercase; letter-spacing: .04em; }
.banner { border-radius: 8px; padding: 12px 16px; color:#fff; font-weight: 600; margin-bottom: 24px; }
.banner.ok { background: var(--pass); } .banner.bad { background: var(--fail); }
details { background:#fff; border:1px solid var(--line); border-radius: 8px; margin-bottom: 8px; }
summary { cursor: pointer; padding: 10px 14px; display: flex; gap: 12px; align-items: center; list-style: none; }
summary::-webkit-details-marker { display: none; }
summary .name { flex: 1; font-weight: 500; }
summary .dur { color: var(--muted); font-variant-numeric: tabular-nums; }
.badge { display: inline-block; min-width: 64px; text-align: center; border-radius: 12px; padding: 1px 8px;
         font-size: 12px; font-weight: 600; color: #fff; }
.PASS { background: var(--pass); } .FAIL { background: var(--fail); } .ERROR { background: var(--error); }
.SKIPPED { background: var(--skip); }
.body { padding: 0 14px 14px; }
.err { color: var(--error); font-weight: 500; margin: 4px 0 12px; }
table { width: 100%; border-collapse: collapse; margin: 8px 0 12px; font-size: 13px; }
th, td { text-align: left; padding: 6px 8px; border-bottom: 1px solid var(--line); vertical-align: top; }
th { color: var(--muted); font-weight: 600; font-size: 12px; }
td.ok { color: var(--pass); font-weight: 600; } td.no { color: var(--fail); font-weight: 600; }
code, .log { font-family: ui-monospace, SFMono-Regular, Consolas, monospace; font-size: 12.5px; }
.log { background:#f6f8fa; border:1px solid var(--line); border-radius: 6px; padding: 8px 10px; white-space: pre-wrap; margin: 0; }
h3 { font-size: 13px; margin: 12px 0 4px; color: var(--muted); }
footer { color: var(--muted); font-size: 12px; margin-top: 24px; }
)css";

std::string ms_text(double ms)
{
    return ms >= 1000.0 ? std::format("{:.2f} s", ms / 1000.0) : std::format("{} ms", std::llround(ms));
}

void card(std::ostream& out, int value, std::string_view label)
{
    out << std::format("<div class=\"card\"><div class=\"n\">{}</div><div class=\"l\">{}</div></div>\n", value, label);
}

}  // namespace

void write_html(const RunReport& report, std::ostream& out)
{
    const RunSummary s = report.summary();
    const bool ok = report.all_passed();

    out << "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n"
           "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n";
    out << std::format("<title>{} - {}</title>\n", xml_escape(report.plan_name), ok ? "PASS" : "FAIL");
    out << "<style>" << kStyle << "</style>\n</head>\n<body>\n<main>\n";

    out << std::format("<h1>{}</h1>\n", xml_escape(report.plan_name));
    out << std::format("<div class=\"meta\">Plan <code>{}</code> &middot; device <code>{}</code> &middot; firmware "
                       "<code>{}</code> &middot; started {} &middot; took {}</div>\n",
                       xml_escape(report.plan_source), xml_escape(report.target),
                       xml_escape(report.firmware_version), xml_escape(report.started_at),
                       ms_text(report.duration_ms));
    out << std::format("<div class=\"banner {}\">{}</div>\n", ok ? "ok" : "bad",
                       ok ? std::format("All {} tests passed", s.total)
                          : std::format("{} of {} tests did not pass", s.total - s.passed, s.total));

    out << "<div class=\"cards\">\n";
    card(out, s.total, "tests");
    card(out, s.passed, "passed");
    card(out, s.failed, "failed");
    card(out, s.errors, "errors");
    card(out, s.skipped, "skipped");
    out << "</div>\n";

    for (const TestRecord& t : report.tests) {
        const std::string_view verdict = verdict_name(t.verdict);
        // Open the tests that need attention.
        out << std::format("<details{}>\n<summary><span class=\"badge {}\">{}</span><span class=\"name\">{}</span>"
                           "<span class=\"dur\">{}</span></summary>\n<div class=\"body\">\n",
                           t.verdict == Verdict::Pass ? "" : " open", verdict, verdict, xml_escape(t.name),
                           ms_text(t.duration_ms));
        if (!t.error.empty()) {
            out << std::format("<div class=\"err\">{}</div>\n", xml_escape(t.error));
        }
        if (!t.checks.empty()) {
            out << "<table>\n<tr><th>Line</th><th>Check</th><th>Measured</th><th>Limit</th><th>Result</th></tr>\n";
            for (const CheckRecord& c : t.checks) {
                out << std::format("<tr><td>{}</td><td><code>{}</code></td><td>{}</td><td>{}</td>"
                                   "<td class=\"{}\">{}</td></tr>\n",
                                   c.line, xml_escape(c.description), xml_escape(c.measured), xml_escape(c.limit),
                                   c.passed ? "ok" : "no", c.passed ? "PASS" : "FAIL");
            }
            out << "</table>\n";
        }
        if (!t.log.empty()) {
            out << "<h3>Log</h3>\n<pre class=\"log\">";
            for (const LogRecord& l : t.log) {
                out << xml_escape(std::format("{:>8.1f} ms  {}{}\n", l.t_ms,
                                              l.line > 0 ? std::format("line {:<4} ", l.line) : std::string(10, ' '),
                                              l.text));
            }
            out << "</pre>\n";
        }
        out << "</div>\n</details>\n";
    }

    const LinkCounters& c = report.link;
    out << std::format("<footer>Link: {} requests, {} retries, {} timeouts, {} stale responses, {} frames received, "
                       "{} CRC errors &middot; vtb-runner {}</footer>\n",
                       c.requests, c.retries, c.timeouts, c.stale_responses, c.rx_frames, c.rx_crc_errors,
                       xml_escape(report.runner_version));
    out << "</main>\n</body>\n</html>\n";
}

}  // namespace vtb
