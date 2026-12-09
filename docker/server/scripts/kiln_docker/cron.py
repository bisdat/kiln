# SPDX-License-Identifier: MIT
"""Standard 5-field cron expression parser and scheduler matcher (stdlib only)."""

from __future__ import annotations

from dataclasses import dataclass
from datetime import datetime, timedelta

ALIASES = {
    "@hourly": "0 * * * *",
    "@daily": "0 0 * * *",
    "@midnight": "0 0 * * *",
    "@weekly": "0 0 * * 0",
    "@monthly": "0 0 1 * *",
}


def _parse_field(expr: str, minimum: int, maximum: int, allow_seven_as_zero: bool = False) -> frozenset[int]:
    out: set[int] = set()
    for part in expr.split(","):
        part = part.strip()
        if not part:
            raise ValueError(f"empty cron field item in {expr!r}")
        if "/" in part:
            base, step_str = part.split("/", 1)
            if not step_str.isdigit() or int(step_str) <= 0:
                raise ValueError(f"invalid cron step {step_str!r} in {expr!r}")
            step = int(step_str)
        else:
            base, step = part, 1

        if base == "*":
            lo, hi = minimum, maximum
        elif "-" in base:
            lo_s, hi_s = base.split("-", 1)
            if not (lo_s.isdigit() and hi_s.isdigit()):
                raise ValueError(f"invalid cron range {base!r} in {expr!r}")
            lo, hi = int(lo_s), int(hi_s)
        else:
            if not base.isdigit():
                raise ValueError(f"invalid cron value {base!r} in {expr!r}")
            val = int(base)
            if "/" in part:
                lo, hi = val, maximum
            else:
                lo, hi = val, val

        if lo < minimum or hi > maximum or lo > hi:
            raise ValueError(f"cron values out of range {minimum}..{maximum}: {part!r}")
        for v in range(lo, hi + 1, step):
            out.add(0 if (allow_seven_as_zero and v == 7) else v)
    if not out:
        raise ValueError(f"cron field {expr!r} matched no values")
    return frozenset(out)


@dataclass(frozen=True)
class CronSchedule:
    raw: str
    minutes: frozenset[int]
    hours: frozenset[int]
    days_of_month: frozenset[int]
    months: frozenset[int]
    days_of_week: frozenset[int]
    dom_wildcard: bool
    dow_wildcard: bool

    @classmethod
    def parse(cls, expr: str) -> CronSchedule:
        cleaned = expr.strip()
        if not cleaned:
            raise ValueError("empty cron expression")
        resolved = ALIASES.get(cleaned.lower(), cleaned)
        fields = resolved.split()
        if len(fields) != 5:
            raise ValueError(f"expected 5 cron fields, got {len(fields)}: {expr!r}")
        f_min, f_hour, f_dom, f_mon, f_dow = fields
        return cls(
            raw=cleaned,
            minutes=_parse_field(f_min, 0, 59),
            hours=_parse_field(f_hour, 0, 23),
            days_of_month=_parse_field(f_dom, 1, 31),
            months=_parse_field(f_mon, 1, 12),
            days_of_week=_parse_field(f_dow, 0, 7, allow_seven_as_zero=True),
            dom_wildcard=(f_dom.strip() == "*"),
            dow_wildcard=(f_dow.strip() == "*"),
        )

    def matches(self, dt: datetime) -> bool:
        if dt.minute not in self.minutes or dt.hour not in self.hours or dt.month not in self.months:
            return False
        # Python weekday(): Monday=0..Sunday=6 -> cron Sunday=0, Monday=1..Saturday=6
        cron_dow = (dt.weekday() + 1) % 7
        dom_match = dt.day in self.days_of_month
        dow_match = cron_dow in self.days_of_week
        if not self.dom_wildcard and not self.dow_wildcard:
            return dom_match or dow_match
        return dom_match and dow_match

    def next_run(self, after: datetime, max_days: int = 366) -> datetime | None:
        cur = after.replace(second=0, microsecond=0) + timedelta(minutes=1)
        limit = cur + timedelta(days=max_days)
        while cur <= limit:
            if self.matches(cur):
                return cur
            cur += timedelta(minutes=1)
        return None
