#!/usr/bin/env python3
"""CLI for atomically maintaining Kiln Launcher's live status feed (feed.json, format 1).

Zero third-party dependencies (standard library only). Safe for production operators and release/pack publish hooks.
"""

from __future__ import annotations

import argparse
from datetime import datetime, timezone
import json
import os
import re
import sys
import tempfile
from pathlib import Path
from typing import Any

SUPPORTED_FORMAT = 1
CHANNELS = ("stable", "dev", "beta")
DISTRIBUTIONS = ("direct", "nexus")
SEVERITIES = ("info", "warning", "critical")
DEFAULT_POLL_SECONDS = {"min": 60, "max": 180}
SHA256_RE = re.compile(r"^[0-9a-fA-F]{64}$")
ID_RE = re.compile(r"^[a-z0-9][a-z0-9._-]{1,63}$")
MAX_FEED_BYTES = 256 * 1024


class FeedError(Exception):
    """Raised when input arguments or an existing feed document fail validation."""


def now_utc_iso() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def parse_iso_timestamp(value: str, field: str) -> datetime:
    raw = value.strip()
    if not raw:
        raise FeedError(f"{field}: timestamp must not be empty")
    normalized = raw[:-1] + "+00:00" if raw.endswith("Z") else raw
    try:
        dt = datetime.fromisoformat(normalized)
    except ValueError as exc:
        raise FeedError(f"{field}: invalid ISO-8601 timestamp {value!r}") from exc
    if dt.tzinfo is None:
        raise FeedError(f"{field}: timestamp {value!r} must include a timezone (for example Z or +00:00)")
    return dt


def validate_iso_timestamp(value: str, field: str) -> str:
    parse_iso_timestamp(value, field)
    return value.strip()


def validate_https_url(value: str, field: str) -> str:
    raw = value.strip()
    if raw != value or not raw.startswith("https://"):
        raise FeedError(f"{field}: URL must start with https:// ({value!r})")
    if any(ch.isspace() or ord(ch) < 0x20 or ord(ch) == 0x7F for ch in raw):
        raise FeedError(f"{field}: URL must not contain whitespace or control characters")
    rest = raw[len("https://") :]
    authority = rest.split("/", 1)[0]
    if not authority or "@" in authority or "?" in authority or "#" in authority or authority.startswith("["):
        raise FeedError(f"{field}: URL has invalid authority ({value!r})")
    host = authority.split(":", 1)[0]
    if "." not in host or host.startswith(".") or host.endswith(".") or host.lower() == "localhost":
        raise FeedError(f"{field}: URL host must be a public domain name ({value!r})")
    return raw


def validate_sha256(value: str, field: str) -> str:
    raw = value.strip()
    if not SHA256_RE.fullmatch(raw):
        raise FeedError(f"{field}: expected 64 hex characters, got {value!r}")
    return raw.lower()


def parse_csv_enum(values: list[str] | None, allowed: tuple[str, ...], field: str, default: list[str]) -> list[str]:
    if not values:
        return list(default)
    out: list[str] = []
    for item in values:
        for part in item.split(","):
            tok = part.strip().lower()
            if not tok:
                continue
            if tok not in allowed:
                raise FeedError(f"{field}: invalid value {tok!r}; expected one of {', '.join(allowed)}")
            if tok not in out:
                out.append(tok)
    if not out:
        raise FeedError(f"{field}: must not be empty")
    return out


def empty_feed() -> dict[str, Any]:
    return {
        "format": SUPPORTED_FORMAT,
        "updatedAt": now_utc_iso(),
        "pollSeconds": dict(DEFAULT_POLL_SECONDS),
        "latest": {"stable": None, "dev": None, "beta": None},
        "packs": None,
        "announcements": [],
    }


def validate_feed_doc(doc: Any) -> list[str]:
    problems: list[str] = []
    if not isinstance(doc, dict):
        return ["root must be a JSON object"]
    if doc.get("format") != SUPPORTED_FORMAT:
        problems.append(f"format must be {SUPPORTED_FORMAT}, got {doc.get('format')!r}")

    updated_at = doc.get("updatedAt")
    if updated_at is not None:
        if not isinstance(updated_at, str):
            problems.append("updatedAt must be an ISO string or null")
        else:
            try:
                validate_iso_timestamp(updated_at, "updatedAt")
            except FeedError as exc:
                problems.append(str(exc))

    poll = doc.get("pollSeconds")
    if poll is not None:
        if not isinstance(poll, dict):
            problems.append("pollSeconds must be an object")
        else:
            pmin = poll.get("min")
            pmax = poll.get("max")
            if not isinstance(pmin, int) or isinstance(pmin, bool) or not (60 <= pmin <= 3600):
                problems.append(f"pollSeconds.min must be an integer in 60..3600, got {pmin!r}")
            if not isinstance(pmax, int) or isinstance(pmax, bool) or not (60 <= pmax <= 3600):
                problems.append(f"pollSeconds.max must be an integer in 60..3600, got {pmax!r}")
            if isinstance(pmin, int) and isinstance(pmax, int) and pmax < pmin:
                problems.append(f"pollSeconds.max ({pmax}) must be >= pollSeconds.min ({pmin})")

    latest = doc.get("latest")
    if latest is not None:
        if not isinstance(latest, dict):
            problems.append("latest must be an object")
        else:
            for ch in CHANNELS:
                entry = latest.get(ch)
                if entry is None:
                    continue
                if not isinstance(entry, dict):
                    problems.append(f"latest.{ch} must be an object or null")
                    continue
                ver = entry.get("version")
                if not isinstance(ver, str) or not ver.strip():
                    problems.append(f"latest.{ch}.version must be a non-empty string")
                if entry.get("summary") is not None and not isinstance(entry["summary"], str):
                    problems.append(f"latest.{ch}.summary must be a string or null")
                for key in ("publishedAt",):
                    if entry.get(key) is not None:
                        if not isinstance(entry[key], str):
                            problems.append(f"latest.{ch}.{key} must be a string or null")
                        else:
                            try:
                                validate_iso_timestamp(entry[key], f"latest.{ch}.{key}")
                            except FeedError as exc:
                                problems.append(str(exc))
                notes_url = entry.get("notesUrl")
                if notes_url is not None:
                    if not isinstance(notes_url, str):
                        problems.append(f"latest.{ch}.notesUrl must be a string or null")
                    else:
                        try:
                            validate_https_url(notes_url, f"latest.{ch}.notesUrl")
                        except FeedError as exc:
                            problems.append(str(exc))

    packs = doc.get("packs")
    if packs is not None:
        if not isinstance(packs, dict):
            problems.append("packs must be an object or null")
        else:
            if packs.get("updatedAt") is not None:
                if not isinstance(packs["updatedAt"], str):
                    problems.append("packs.updatedAt must be a string or null")
                else:
                    try:
                        validate_iso_timestamp(packs["updatedAt"], "packs.updatedAt")
                    except FeedError as exc:
                        problems.append(str(exc))
            if packs.get("indexSha256") is not None:
                if not isinstance(packs["indexSha256"], str):
                    problems.append("packs.indexSha256 must be a string or null")
                else:
                    try:
                        validate_sha256(packs["indexSha256"], "packs.indexSha256")
                    except FeedError as exc:
                        problems.append(str(exc))
            if packs.get("latestBuild") is not None and not isinstance(packs["latestBuild"], str):
                problems.append("packs.latestBuild must be a string or null")

    anns = doc.get("announcements")
    if anns is not None:
        if not isinstance(anns, list):
            problems.append("announcements must be a list")
        else:
            seen_ids: set[str] = set()
            for idx, ann in enumerate(anns):
                prefix = f"announcements[{idx}]"
                if not isinstance(ann, dict):
                    problems.append(f"{prefix} must be an object")
                    continue
                aid = ann.get("id")
                if not isinstance(aid, str) or not aid.strip():
                    problems.append(f"{prefix}.id must be a non-empty string")
                elif aid in seen_ids:
                    problems.append(f"{prefix}.id {aid!r} is duplicated")
                else:
                    seen_ids.add(aid)
                sev = ann.get("severity")
                if sev not in SEVERITIES:
                    problems.append(f"{prefix}.severity must be one of {SEVERITIES}, got {sev!r}")
                title = ann.get("title")
                if not isinstance(title, str) or not title.strip():
                    problems.append(f"{prefix}.title must be a non-empty string")
                action_url = ann.get("actionUrl")
                if action_url is not None:
                    if not isinstance(action_url, str):
                        problems.append(f"{prefix}.actionUrl must be a string or null")
                    else:
                        try:
                            validate_https_url(action_url, f"{prefix}.actionUrl")
                        except FeedError as exc:
                            problems.append(str(exc))
                for str_key in ("body", "actionLabel", "minVersion", "maxVersion"):
                    if ann.get(str_key) is not None and not isinstance(ann[str_key], str):
                        problems.append(f"{prefix}.{str_key} must be a string or null")
                for list_key, allowed in (("channels", CHANNELS), ("distributions", DISTRIBUTIONS)):
                    val = ann.get(list_key)
                    if val is not None:
                        if not isinstance(val, list) or any(v not in allowed for v in val):
                            problems.append(f"{prefix}.{list_key} must only contain {allowed}")
                parsed_ts: dict[str, datetime] = {}
                for ts_key in ("startsAt", "expiresAt"):
                    if ann.get(ts_key) is not None:
                        if not isinstance(ann[ts_key], str):
                            problems.append(f"{prefix}.{ts_key} must be a string or null")
                        else:
                            try:
                                parsed_ts[ts_key] = parse_iso_timestamp(ann[ts_key], f"{prefix}.{ts_key}")
                            except FeedError as exc:
                                problems.append(str(exc))
                if "startsAt" in parsed_ts and "expiresAt" in parsed_ts and parsed_ts["expiresAt"] <= parsed_ts["startsAt"]:
                    problems.append(f"{prefix}.expiresAt must be later than startsAt")
                for bool_key in ("dismissible", "notify"):
                    if bool_key in ann and not isinstance(ann[bool_key], bool):
                        problems.append(f"{prefix}.{bool_key} must be a boolean")
    return problems


def load_feed(path: Path, create_if_missing: bool) -> dict[str, Any]:
    if not path.exists():
        if create_if_missing:
            return empty_feed()
        raise FeedError(f"{path}: file does not exist")
    text = path.read_text(encoding="utf-8")
    if not text.strip():
        if create_if_missing:
            return empty_feed()
        raise FeedError(f"{path}: file is empty")
    try:
        doc = json.loads(text)
    except json.JSONDecodeError as exc:
        raise FeedError(f"{path}: invalid JSON: {exc}") from exc
    problems = validate_feed_doc(doc)
    if problems:
        raise FeedError(f"{path}: validation failed: {'; '.join(problems)}")
    # Ensure canonical skeleton keys exist (even if present as null) while keeping unknown future fields untouched.
    if doc.get("pollSeconds") is None:
        doc["pollSeconds"] = dict(DEFAULT_POLL_SECONDS)
    if doc.get("latest") is None:
        doc["latest"] = {}
    latest = doc["latest"]
    for ch in CHANNELS:
        latest.setdefault(ch, None)
    doc.setdefault("packs", None)
    if doc.get("announcements") is None:
        doc["announcements"] = []
    return doc


def write_feed_atomic(path: Path, doc: dict[str, Any]) -> None:
    problems = validate_feed_doc(doc)
    if problems:
        raise FeedError(f"refusing to write invalid feed: {'; '.join(problems)}")
    payload = json.dumps(doc, indent=2, ensure_ascii=False) + "\n"
    if len(payload.encode("utf-8")) > MAX_FEED_BYTES:
        raise FeedError(f"refusing to write feed exceeding {MAX_FEED_BYTES // 1024} KiB limit")
    parent = path.parent
    parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(prefix=f".{path.name}.", suffix=".tmp", dir=str(parent))
    tmp_path = Path(tmp_name)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as handle:
            handle.write(payload)
            handle.flush()
            os.fsync(handle.fileno())
        os.chmod(tmp_path, 0o644)
        os.replace(tmp_path, path)
    except Exception:
        try:
            tmp_path.unlink(missing_ok=True)
        except OSError:
            pass
        raise


def cmd_set_release(args: argparse.Namespace) -> int:
    path = Path(args.file)
    doc = load_feed(path, create_if_missing=True)
    published_at = validate_iso_timestamp(args.published_at, "--published-at") if args.published_at else now_utc_iso()
    notes_url = validate_https_url(args.notes_url, "--notes-url") if args.notes_url else None
    version = args.version.strip()
    if not version:
        raise FeedError("--version must not be empty")
    doc["latest"][args.channel] = {
        "version": version,
        "publishedAt": published_at,
        "summary": args.summary if args.summary is not None else None,
        "notesUrl": notes_url,
    }
    doc["updatedAt"] = now_utc_iso()
    write_feed_atomic(path, doc)
    print(f"set latest.{args.channel} = {version} in {path}")
    return 0


def cmd_set_packs(args: argparse.Namespace) -> int:
    path = Path(args.file)
    doc = load_feed(path, create_if_missing=True)
    updated_at = validate_iso_timestamp(args.updated_at, "--updated-at")
    index_sha256 = validate_sha256(args.index_sha256, "--index-sha256") if args.index_sha256 else None
    latest_build = args.latest_build.strip() if args.latest_build and args.latest_build.strip() else None
    doc["packs"] = {
        "updatedAt": updated_at,
        "indexSha256": index_sha256,
        "latestBuild": latest_build,
    }
    doc["updatedAt"] = now_utc_iso()
    write_feed_atomic(path, doc)
    print(f"set packs.updatedAt = {updated_at} in {path}")
    return 0


def cmd_announce_add(args: argparse.Namespace) -> int:
    path = Path(args.file)
    doc = load_feed(path, create_if_missing=True)
    aid = args.id.strip()
    title = args.title.strip()
    if not ID_RE.fullmatch(aid):
        raise FeedError("--id must be 2..64 lowercase letters, digits, '.', '_', or '-', starting with a letter or digit")
    if not title:
        raise FeedError("--title must not be empty")
    action_label = args.action_label.strip() if args.action_label else None
    action_url = validate_https_url(args.action_url, "--action-url") if args.action_url else None
    if action_url and not action_label:
        raise FeedError("--action-label is required when --action-url is provided")
    if action_label and not action_url:
        raise FeedError("--action-url is required when --action-label is provided")
    starts_at = validate_iso_timestamp(args.starts_at, "--starts-at") if args.starts_at else None
    expires_at = validate_iso_timestamp(args.expires_at, "--expires-at") if args.expires_at else None
    if starts_at and expires_at and parse_iso_timestamp(expires_at, "--expires-at") <= parse_iso_timestamp(starts_at, "--starts-at"):
        raise FeedError("--expires-at must be later than --starts-at")
    channels = parse_csv_enum(args.channels, CHANNELS, "--channels", list(CHANNELS))
    distributions = parse_csv_enum(args.distributions, DISTRIBUTIONS, "--distributions", list(DISTRIBUTIONS))

    entry = {
        "id": aid,
        "severity": args.severity,
        "title": title,
        "body": args.body,
        "actionLabel": action_label,
        "actionUrl": action_url,
        "channels": channels,
        "distributions": distributions,
        "minVersion": args.min_version.strip() if args.min_version else None,
        "maxVersion": args.max_version.strip() if args.max_version else None,
        "dismissible": not args.non_dismissible,
        "notify": bool(args.notify),
        "startsAt": starts_at,
        "expiresAt": expires_at,
    }
    anns = [a for a in doc.get("announcements", []) if a.get("id") != aid]
    anns.append(entry)
    doc["announcements"] = anns
    doc["updatedAt"] = now_utc_iso()
    write_feed_atomic(path, doc)
    print(f"added announcement {aid!r} ({args.severity}) in {path}")
    return 0


def cmd_announce_remove(args: argparse.Namespace) -> int:
    path = Path(args.file)
    doc = load_feed(path, create_if_missing=False)
    before = len(doc["announcements"])
    doc["announcements"] = [a for a in doc["announcements"] if a.get("id") != args.id]
    removed = before - len(doc["announcements"])
    doc["updatedAt"] = now_utc_iso()
    write_feed_atomic(path, doc)
    print(f"removed {removed} announcement(s) matching {args.id!r} in {path}")
    return 0


def cmd_announce_clear(args: argparse.Namespace) -> int:
    path = Path(args.file)
    doc = load_feed(path, create_if_missing=False)
    count = len(doc["announcements"])
    doc["announcements"] = []
    doc["updatedAt"] = now_utc_iso()
    write_feed_atomic(path, doc)
    print(f"cleared {count} announcement(s) in {path}")
    return 0


def cmd_announce_list(args: argparse.Namespace) -> int:
    path = Path(args.file)
    doc = load_feed(path, create_if_missing=False)
    anns = doc["announcements"]
    if not anns:
        print("(no announcements)")
        return 0
    for ann in anns:
        ch = ",".join(ann.get("channels") or [])
        dist = ",".join(ann.get("distributions") or [])
        print(f"{ann['id']}\t{ann['severity']}\t[{ch}]\t[{dist}]\t{ann['title']}")
    return 0


def cmd_validate(args: argparse.Namespace) -> int:
    path = Path(args.file)
    doc = load_feed(path, create_if_missing=False)
    print(f"OK: {path} (format {doc['format']}, announcements {len(doc['announcements'])})")
    return 0


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description="Maintain Kiln Launcher's live status feed (feed.json)")
    sub = p.add_subparsers(dest="cmd", required=True)

    sr = sub.add_parser("set-release", help="Set latest release entry for a channel")
    sr.add_argument("file")
    sr.add_argument("--channel", required=True, choices=CHANNELS)
    sr.add_argument("--version", required=True)
    sr.add_argument("--published-at", default=None)
    sr.add_argument("--summary", default=None)
    sr.add_argument("--notes-url", default=None)
    sr.set_defaults(func=cmd_set_release)

    sp = sub.add_parser("set-packs", help="Set build pack index metadata")
    sp.add_argument("file")
    sp.add_argument("--updated-at", required=True)
    sp.add_argument("--index-sha256", default=None)
    sp.add_argument("--latest-build", default=None)
    sp.set_defaults(func=cmd_set_packs)

    ann = sub.add_parser("announce", help="Manage active announcements")
    ann_sub = ann.add_subparsers(dest="announce_cmd", required=True)

    aa = ann_sub.add_parser("add", help="Add or replace an announcement by id")
    aa.add_argument("file")
    aa.add_argument("--id", required=True)
    aa.add_argument("--severity", required=True, choices=SEVERITIES)
    aa.add_argument("--title", required=True)
    aa.add_argument("--body", default=None)
    aa.add_argument("--action-label", default=None)
    aa.add_argument("--action-url", default=None)
    aa.add_argument("--channels", nargs="+", default=None)
    aa.add_argument("--distributions", nargs="+", default=None)
    aa.add_argument("--min-version", default=None)
    aa.add_argument("--max-version", default=None)
    aa.add_argument("--starts-at", default=None)
    aa.add_argument("--expires-at", default=None)
    aa.add_argument("--non-dismissible", action="store_true")
    aa.add_argument("--notify", action="store_true")
    aa.set_defaults(func=cmd_announce_add)

    ar = ann_sub.add_parser("remove", help="Remove an announcement by id")
    ar.add_argument("file")
    ar.add_argument("--id", required=True)
    ar.set_defaults(func=cmd_announce_remove)

    ac = ann_sub.add_parser("clear", help="Remove all announcements")
    ac.add_argument("file")
    ac.set_defaults(func=cmd_announce_clear)

    al = ann_sub.add_parser("list", help="List announcements")
    al.add_argument("file")
    al.set_defaults(func=cmd_announce_list)

    val = sub.add_parser("validate", help="Validate feed.json schema")
    val.add_argument("file")
    val.set_defaults(func=cmd_validate)

    return p


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        return args.func(args)
    except FeedError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
