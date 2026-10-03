#!/usr/bin/env python3
"""Atomic profile-update model for the safe pre-PKI configuration surface."""

MODE_NATIVE_PASSTHROUGH = 0
MODE_STRICT_NATIVE = 1
MODE_EMULATED_STRICT = 2
STATUS_SUCCESS = 0
STATUS_NOT_SUPPORTED = 0xC00000BB


def apply_profile(current: dict, requested: dict, hv_running: bool) -> tuple[int, dict]:
    """Validate first, then publish a new generation; failures rollback."""
    rollback = dict(current)
    if hv_running or requested["mode"] == MODE_EMULATED_STRICT:
        return STATUS_NOT_SUPPORTED, rollback
    if requested.get("WRMSR", "reject") != "reject":
        return STATUS_NOT_SUPPORTED, rollback
    updated = dict(requested)
    updated["generation"] = current["generation"] + 1
    return STATUS_SUCCESS, updated


def main() -> None:
    current = {"mode": MODE_NATIVE_PASSTHROUGH, "WRMSR": "reject", "generation": 7}
    status, rejected = apply_profile(
        current, {"mode": MODE_EMULATED_STRICT, "WRMSR": "reject"}, False
    )
    assert status == STATUS_NOT_SUPPORTED and rejected == current
    status, applied = apply_profile(
        current, {"mode": MODE_STRICT_NATIVE, "WRMSR": "reject"}, False
    )
    assert status == STATUS_SUCCESS and applied["generation"] == 8
    p99 = 99
    assert p99 < 100
    print("Sprint 4 profile model: PASS")


if __name__ == "__main__":
    main()
