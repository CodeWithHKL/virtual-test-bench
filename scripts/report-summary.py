#!/usr/bin/env python3
"""Turn a vtb-runner JSON report into a Markdown summary.

CI uses it to show results on the GitHub Actions run page.
    python3 scripts/report-summary.py build/host/reports/report.json >> "$GITHUB_STEP_SUMMARY"
"""
import json
import sys

ICONS = {"PASS": "✅", "FAIL": "❌", "ERROR": "⚠️", "SKIPPED": "⏭️"}


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    try:
        with open(sys.argv[1], encoding="utf-8") as f:
            report = json.load(f)
    except FileNotFoundError:
        print("No test report: the integration test did not run.")
        return 0

    s = report["summary"]
    verdict = "all passed" if report["passed"] else f"{s['total'] - s['passed']} did not pass"
    print(f"## {report['plan']}: {s['passed']}/{s['total']} tests passed ({verdict})\n")
    print(f"Firmware `{report['firmware_version']}`, {report['duration_ms'] / 1000:.1f} s, "
          f"vtb-runner {report['runner_version']}\n")
    print("| | Test | Time | Details |")
    print("|---|---|---|---|")
    for t in report["tests"]:
        failed = [c for c in t["checks"] if not c["passed"]]
        details = t.get("error", "") or "; ".join(
            f"line {c['line']}: measured {c['measured']}, limit {c['limit']}" for c in failed)
        print(f"| {ICONS.get(t['verdict'], t['verdict'])} | {t['name']} | {t['duration_ms']:.0f} ms | "
              f"{details.replace('|', '/')} |")
    return 0


if __name__ == "__main__":
    sys.exit(main())
