#!/usr/bin/env python3
"""Deterministic model for the bounded Phase C T0-T3 profiling buffer."""

from dataclasses import dataclass
from statistics import median


sample_limit = 256


@dataclass(frozen=True)
class Sample:
    t0: int
    t1: int
    t2: int
    t3: int

    def monotonic(self) -> bool:
        return self.t0 <= self.t1 <= self.t2 <= self.t3

    def delta(self) -> int:
        return self.t3 - self.t0

    def dispatch(self) -> int:
        return self.t2 - self.t1


def percentile(values: list[int], percent: int) -> int:
    assert values and 0 <= percent <= 100
    ordered = sorted(values)
    index = ((len(ordered) - 1) * percent + 99) // 100
    return ordered[index]


def publish(samples: list[Sample], attempts: list[Sample]) -> int:
    """Model publish-after-T3 with bounded saturation behavior."""
    for sample in attempts:
        if len(samples) >= sample_limit:
            break
        assert sample.monotonic(), "non-monotonic T0-T3 sample"
        samples.append(sample)
    published_count = len(samples)
    assert published_count <= sample_limit
    return published_count


def main() -> None:
    old_model = [Sample(0, 25, 85, 130 + i) for i in range(32)]
    new_model = [Sample(0, 10, 28, 48 + i) for i in range(32)]
    bounded: list[Sample] = []
    published_count = publish(bounded, new_model * 20)
    assert published_count == sample_limit, "saturation must stop at sample_limit"
    deltas = [sample.delta() for sample in new_model]
    dispatch = [sample.dispatch() for sample in new_model]
    p50 = int(median(deltas))
    p95 = percentile(deltas, 95)
    p99 = percentile(deltas, 99)
    assert p50 <= p95 <= p99
    assert percentile([sample.delta() for sample in new_model], 99) < percentile(
        [sample.delta() for sample in old_model], 99
    )
    assert max(dispatch) < p99
    print("Phase C fastpath latency model: PASS")


if __name__ == "__main__":
    main()
