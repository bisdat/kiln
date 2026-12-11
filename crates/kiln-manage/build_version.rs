// SPDX-License-Identifier: MIT
// What a build of this tree calls itself: one function, included by build.rs (`#[path]`) and by tests/contracts.rs, which
// runs it on the cases of tools/release/testdata/effective-version.json (the same table checks tools/release/version.sh
// build, native/cmake/kiln_version.cmake and managed/KilnVersion.props: tools/release/test_version.py).
//
// A release export's VERSION is the release's own (0.2.0-dev.32.37, 0.2.0) and stays as it is. A tree's committed VERSION is
// the working version (0.2.0-dev: a pre-release whose last identifier is not a number), which sorts below every release, so
// a mod's `kiln: ">=0.2.0-dev.32.36"` read as too new for a local build of 32.37's code. There the build is the tree's
// current release, from the "**Current:** Kiln 0.2.0-dev.32.37, ..." line of versions.md, plus ".local":
// 0.2.0-dev.32.37.local, which semver puts above 0.2.0-dev.32.37 and below 0.2.0-dev.32.38. No such line, or another X.Y.Z
// than VERSION's (after a stable release, until it is updated): VERSION as it is.
#![allow(dead_code)]

fn ident(s: &str) -> bool {
    !s.is_empty() && s.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'-')
}

/// `X.Y.Z-<identifiers>`: (X.Y.Z, the identifiers), no build metadata, every part well formed.
fn split_pre(v: &str) -> Option<(&str, Vec<&str>)> {
    let (core, pre) = v.split_once('-')?;
    let nums: Vec<&str> = core.split('.').collect();
    let number = |n: &&str| !n.is_empty() && n.bytes().all(|c| c.is_ascii_digit());
    (nums.len() == 3 && nums.iter().all(number)).then_some(())?;
    let ids: Vec<&str> = pre.split('.').collect();
    ids.iter().all(|i| ident(i)).then_some((core, ids))
}

/// The working version: a pre-release whose last identifier is not all digits (0.2.0-dev).
pub fn is_working(v: &str) -> bool {
    split_pre(v).is_some_and(|(_, ids)| ids.last().is_some_and(|l| !l.bytes().all(|c| c.is_ascii_digit())))
}

/// The version `versions.md` calls current: the token after the first line's "**Current:** Kiln " (letters, digits and . + -).
pub fn current_release(versions_page: &str) -> Option<&str> {
    let rest = versions_page.lines().find_map(|l| l.strip_prefix("**Current:** Kiln "))?;
    let end = rest.bytes().position(|c| !(c.is_ascii_alphanumeric() || matches!(c, b'.' | b'+' | b'-'))).unwrap_or(rest.len());
    Some(&rest[..end])
}

/// VERSION's text and versions.md's text -> the version the build stamps.
pub fn effective(version_file: &str, versions_page: &str) -> String {
    let v = version_file.lines().next().unwrap_or("").trim();
    if !is_working(v) {
        return v.to_string();
    }
    let base = v.split('-').next().unwrap_or("");
    match current_release(versions_page).and_then(|c| split_pre(c).map(|(core, ids)| (c, core, ids))) {
        Some((cur, core, ids)) if core == base && ids.last().is_some_and(|l| l.bytes().all(|c| c.is_ascii_digit())) => format!("{cur}.local"),
        _ => v.to_string(),
    }
}
