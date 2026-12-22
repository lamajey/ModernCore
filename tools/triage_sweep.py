# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0
"""Read every open report once and write down what each of them is missing.

    python3 tools/triage_sweep.py --repo xKumorio/ModernCore --out triage-report.md
    python3 tools/triage_sweep.py --dry-run          # counts only, no file

Read-only: it posts no comments and adds no labels. The point is one pass over the
tracker, so duplicates and reports without data can be closed in one sitting.
"""

import argparse
import json
import os
import sys
import urllib.error
import urllib.request
from collections import Counter, defaultdict

from crash_symbols import symbolize
from triage_rules import Report, crash_address, has_log, judge, parse_sections, report_number

API = "https://api.github.com"


def _get(url, token):
    request = urllib.request.Request(url)
    request.add_header("Accept", "application/vnd.github+json")
    if token:
        request.add_header("Authorization", f"token {token}")
    with urllib.request.urlopen(request, timeout=30) as response:
        return json.loads(response.read().decode() or "[]")


def open_issues(repo, token, pages=6):
    issues = []
    for page in range(1, pages + 1):
        try:
            batch = _get(f"{API}/repos/{repo}/issues?state=open&per_page=100&page={page}", token)
        except urllib.error.HTTPError as error:
            print(f"cannot list issues: {error}", file=sys.stderr)
            break
        for item in batch:
            if "pull_request" in item:
                continue
            issues.append(item)
        if len(batch) < 100:
            break
    return issues


def build_report(repo, issues):
    others = [Report(item["number"], item.get("title", ""), item.get("body") or "") for item in issues]
    missing_report, missing_info, usable = [], [], []
    symbols = Counter()
    by_address = defaultdict(list)

    for item in issues:
        number = item["number"]
        body = item.get("body") or ""
        verdict = judge(number, body, others)
        sections = parse_sections(body)
        address = crash_address(body)
        if address is not None:
            hit = symbolize(address)
            if hit is not None and hit.near:
                symbols[hit.symbol.name] += 1
                by_address[hit.symbol.name].append(number)
        row = (number, item.get("title", ""), sections.get("проект", "").strip())
        if "needs-report" in verdict.labels:
            missing_report.append(row)
        if "needs-info" in verdict.labels:
            missing_info.append(row)
        if not verdict.labels:
            usable.append(row)

    lines = [f"# Разбор открытых заявок {repo}", ""]
    lines.append(f"Всего открытых: {len(issues)}. Годных: {len(usable)}. "
                 f"Без репорта или лога: {len(missing_report)}. Без внятного описания: {len(missing_info)}.")
    lines.append("")

    if by_address:
        lines += ["## Куда чаще всего падает", ""]
        for name, numbers in sorted(by_address.items(), key=lambda kv: (-len(kv[1]), kv[0])):
            refs = ", ".join(f"#{n}" for n in sorted(numbers))
            lines.append(f"* `{name}` — {len(numbers)}: {refs}")
        lines.append("")

    if missing_report:
        lines += ["## Без номера репорта и без лога", ""]
        for number, title, project in sorted(missing_report):
            suffix = f" ({project})" if project else ""
            lines.append(f"* #{number} — {title}{suffix}")
        lines.append("")

    if missing_info:
        lines += ["## Без внятного описания", ""]
        for number, title, project in sorted(missing_info):
            lines.append(f"* #{number} — {title}")
        lines.append("")

    duplicates = []
    for item in issues:
        verdict = judge(item["number"], item.get("body") or "", others)
        older = [n for n, _ in verdict.duplicates if n < item["number"]]
        if older:
            duplicates.append((item["number"], sorted(older)))
    if duplicates:
        lines += ["## Похожие заявки", ""]
        for number, older in sorted(duplicates):
            lines.append(f"* #{number} повторяет " + ", ".join(f"#{n}" for n in older))
        lines.append("")

    with_number = with_log = 0
    for item in issues:
        sections = parse_sections(item.get("body") or "")
        with_number += report_number(sections) is not None
        with_log += has_log(sections)
    lines.append(f"С номером репорта: {with_number}. С приложенным логом: {with_log}.")
    return "\n".join(lines) + "\n", symbols


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--repo", default=os.environ.get("GITHUB_REPOSITORY", "xKumorio/ModernCore"))
    parser.add_argument("--out", default="triage-report.md")
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args()

    token = os.environ.get("GH_TOKEN") or os.environ.get("GITHUB_TOKEN") or ""
    issues = open_issues(args.repo, token)
    if not issues:
        print("no open issues read", file=sys.stderr)
        return 1
    report, symbols = build_report(args.repo, issues)
    print(f"read {len(issues)} open reports, {len(symbols)} crash symbols")
    if args.dry_run:
        return 0
    with open(args.out, "w", encoding="utf-8") as handle:
        handle.write(report)
    print(f"written {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
