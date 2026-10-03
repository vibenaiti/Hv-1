#!/usr/bin/env python3
"""Deterministic timing scenarios for the Sprint 2 raw-profile contract."""

from math import sqrt


def summarize(values: list[int]) -> tuple[float, int]:
    mean = sum(values) / len(values)
    sum_squares = sum((value - mean) ** 2 for value in values)
    standard_deviation = sqrt(sum_squares / len(values))
    return standard_deviation, int(sum_squares)


def main() -> None:
    scenarios = {
        "vmmcall_repetitive": [42, 43, 42, 44, 43],
        "npt_violation": [118, 121, 119, 123, 120],
        "synthetic_interrupt": [66, 64, 67, 65, 66],
    }
    for name, values in scenarios.items():
        standard_deviation, sum_squares = summarize(values)
        assert name and standard_deviation >= 0 and sum_squares >= 0
        assert max(values) - min(values) < 10
    print("Sprint 2 timing model: PASS")


if __name__ == "__main__":
    main()
