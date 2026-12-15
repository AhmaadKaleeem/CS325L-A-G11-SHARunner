"""Compare observed contract transcripts against the versioned test vectors."""

import argparse
import json
from pathlib import Path

FIXTURES = Path(__file__).with_name("cases.json")


def read_cases():
    document = json.loads(FIXTURES.read_text(encoding="utf-8"))
    cases = {}
    for case in document["cases"]:
        case_id = case["id"]
        if case_id in cases or not case["target"]:
            raise ValueError(f"Duplicate or incomplete case: {case_id}")
        for group in ("stimuli", "expected"):
            events = case[group]
            if not isinstance(events, list) or not events:
                raise ValueError(f"{case_id} requires {group} events")
            for event in events:
                if set(event) != {"channel", "value"}:
                    raise ValueError(f"{case_id} event needs channel and value")
                if not all(isinstance(value, str) and value for value in event.values()):
                    raise ValueError(f"{case_id} event fields must be nonempty strings")
        cases[case_id] = case["expected"]
    return cases


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("observations", type=Path, nargs="?")
    parser.add_argument("case_ids", nargs="*")
    parser.add_argument("--check-fixtures", action="store_true")
    args = parser.parse_args()
    expected = read_cases()
    if args.check_fixtures:
        print(f"{len(expected)} contract fixtures validated")
        return 0
    if args.observations is None:
        parser.error("Supply an observations file or use --check-fixtures")
    observed = json.loads(args.observations.read_text(encoding="utf-8"))
    if not isinstance(observed, dict):
        parser.error("Observations must be an object keyed by case ID")
    checked_ids = args.case_ids or list(expected)
    unknown = (set(checked_ids) | set(observed)) - set(expected)
    if unknown:
        parser.error(f"Unknown case IDs: {', '.join(sorted(unknown))}")
    failed = False
    for case_id in checked_ids:
        actual = observed.get(case_id)
        if actual == expected[case_id]:
            print(f"PASS {case_id}")
        else:
            failed = True
            print(f"FAIL {case_id}: expected {expected[case_id]!r}, observed {actual!r}")
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
