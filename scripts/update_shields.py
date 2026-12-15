#!/usr/bin/env python3
"""Update README.md with test and documentation coverage shields.

Verifies Doxygen XML symbol coverage and gcovr line, function, and branch
coverage across `include/cfc/` and `src/`.
"""

from __future__ import annotations

import argparse
import glob
import os
import re
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET
from typing import Any


def run_cmd(cmd: list[str], **kwargs: Any) -> None:
    """Run a shell command and raise on non-zero exit."""
    print(f"Running: {' '.join(cmd)}")
    subprocess.check_call(cmd, **kwargs)


def _remove_gcda_files(build_dir: str) -> None:
    """Remove stale .gcda profiling files under build_dir before re-running tests."""
    for root, _, files in os.walk(build_dir):
        for fname in files:
            if fname.endswith(".gcda"):
                try:
                    os.remove(os.path.join(root, fname))
                except OSError:
                    pass


def _is_coverage_stale(build_dir: str) -> bool:
    """Return True if build_dir lacks .gcda files or sources are newer than .gcda."""
    if not os.path.isdir(build_dir):
        return True
    gcda_mtimes: list[float] = []
    for root, _, files in os.walk(build_dir):
        if "_deps" in root:
            continue
        for fname in files:
            if fname.endswith(".gcda"):
                gcda_mtimes.append(os.path.getmtime(os.path.join(root, fname)))
    if not gcda_mtimes:
        return True
    cov_mtime = min(gcda_mtimes)
    for check_path in ("CMakeLists.txt", "src", "include", "tests"):
        if os.path.isfile(check_path):
            if os.path.getmtime(check_path) > cov_mtime:
                return True
        elif os.path.isdir(check_path):
            for root, _, files in os.walk(check_path):
                for fname in files:
                    if (
                        fname.endswith((".c", ".h", ".txt", ".cmake"))
                        and os.path.getmtime(os.path.join(root, fname)) > cov_mtime
                    ):
                        return True
    return False


def _clean_build_dir(build_dir: str) -> None:
    """Clear build_dir contents while preserving any outer directory symlink."""
    if os.path.islink(build_dir):
        target = os.path.realpath(build_dir)
        if os.path.isdir(target):
            for entry in os.listdir(target):
                epath = os.path.join(target, entry)
                if os.path.isdir(epath) and not os.path.islink(epath):
                    shutil.rmtree(epath, ignore_errors=True)
                else:
                    try:
                        os.remove(epath)
                    except OSError:
                        pass
        else:
            os.makedirs(target, exist_ok=True)
    elif os.path.exists(build_dir):
        shutil.rmtree(build_dir, ignore_errors=True)


def _is_relocated_build_dir(build_dir: str) -> bool:
    """Return True if build_dir contains CMake artifacts created at another path."""
    logical_build = os.path.abspath(build_dir)
    real_build = os.path.realpath(build_dir)
    for marker in ("CMakeCache.txt", "Makefile", "compile_commands.json"):
        mpath = os.path.join(build_dir, marker)
        if os.path.isfile(mpath):
            try:
                with open(mpath, "r", encoding="utf-8", errors="ignore") as fh:
                    head = fh.read(16384)
                if marker == "CMakeCache.txt":
                    match = re.search(
                        r"^CMAKE_CACHEFILE_DIR:INTERNAL=(.+)$", head, re.MULTILINE
                    )
                    if match:
                        cached = match.group(1).strip()
                        if (
                            cached != logical_build
                            and os.path.realpath(cached) != real_build
                        ):
                            return True
                elif logical_build not in head and real_build not in head:
                    return True
            except OSError:
                return True
    return False


def ensure_coverage_data(build_dir: str) -> None:
    """Configure, build, and run tests with coverage enabled."""
    env = os.environ.copy()
    for git_var in ("GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE"):
        env.pop(git_var, None)
    env["ASAN_OPTIONS"] = "allocator_may_return_null=1"
    if os.path.islink(build_dir):
        os.makedirs(os.path.realpath(build_dir), exist_ok=True)
    if os.path.isdir(build_dir) and _is_relocated_build_dir(build_dir):
        _clean_build_dir(build_dir)
    had_existing_dir = os.path.isdir(build_dir)
    if had_existing_dir:
        _remove_gcda_files(build_dir)
    cmake_cfg_cmd = [
        "cmake",
        "-B",
        build_dir,
        "-S",
        ".",
        "-DBUILD_TESTING=ON",
        "-DCFC_ENABLE_COVERAGE=ON",
    ]
    try:
        run_cmd(cmake_cfg_cmd, env=env)
    except subprocess.CalledProcessError:
        if not had_existing_dir:
            raise
        _clean_build_dir(build_dir)
        run_cmd(cmake_cfg_cmd, env=env)
    run_cmd(["cmake", "--build", build_dir, "--parallel"], env=env)
    run_cmd(
        ["ctest", "--test-dir", build_dir, "--output-on-failure", "--timeout", "120"],
        env=env,
    )


def get_test_coverage(build_dir: str) -> tuple[float, float, float]:
    """Calculate (line_pct, func_pct, branch_pct) test coverage via gcovr."""
    if _is_coverage_stale(build_dir):
        ensure_coverage_data(build_dir)

    gcovr_cmd = [
        "gcovr",
        "-s",
        "-r",
        ".",
        build_dir,
        "--object-directory",
        build_dir,
        "-f",
        "src/.*",
        "-f",
        "include/.*",
    ]
    result = subprocess.run(gcovr_cmd, capture_output=True, text=True, check=False)
    if result.returncode != 0 or "(0 out of " in result.stdout:
        ensure_coverage_data(build_dir)
        result = subprocess.run(gcovr_cmd, capture_output=True, text=True, check=False)

    if result.returncode != 0:
        print(result.stderr, file=sys.stderr)
        return (0.0, 0.0, 0.0)

    print(result.stdout.strip())
    line_m = re.search(r"lines:\s+([\d\.]+)%", result.stdout)
    func_m = re.search(r"functions:\s+([\d\.]+)%", result.stdout)
    branch_m = re.search(r"branches:\s+([\d\.]+)%", result.stdout)

    lines_pct = float(line_m.group(1)) if line_m else 0.0
    funcs_pct = float(func_m.group(1)) if func_m else 100.0
    branches_pct = float(branch_m.group(1)) if branch_m else 100.0
    return (lines_pct, funcs_pct, branches_pct)


def _has_text_or_children(elem: Any) -> bool:
    """Return True if an XML element has non-empty text or child elements."""
    if elem is None:
        return False
    if elem.text and elem.text.strip():
        return True
    return len(list(elem)) > 0


def get_doc_coverage() -> float:
    """Run Doxygen and compute percentage of documented symbols from XML."""
    shutil.rmtree("docs/xml", ignore_errors=True)
    try:
        run_cmd(["doxygen", "Doxyfile"], cwd="docs")
    except subprocess.CalledProcessError as exc:
        if exc.returncode < 0:
            shutil.rmtree("docs/html", ignore_errors=True)
            shutil.rmtree("docs/xml", ignore_errors=True)
            run_cmd(["doxygen", "Doxyfile"], cwd="docs")
        else:
            raise
    total = 0
    documented = 0

    for xml_path in sorted(glob.glob("docs/xml/*.xml")):
        if xml_path.endswith("index.xml"):
            continue
        tree = ET.parse(xml_path)
        root = tree.getroot()
        for compounddef in root.findall(".//compounddef"):
            kind = compounddef.get("kind")
            if kind in ["class", "struct", "union", "file", "group"]:
                total += 1
                brief = compounddef.find("briefdescription")
                deta = compounddef.find("detaileddescription")
                if _has_text_or_children(brief) or _has_text_or_children(deta):
                    documented += 1
                else:
                    cname = compounddef.find("compoundname")
                    print(
                        f"Undocumented compound: {cname.text if cname is not None else 'unknown'}"
                    )

            for memberdef in compounddef.findall(".//memberdef"):
                mkind = memberdef.get("kind")
                if mkind == "friend":
                    continue
                total += 1
                brief = memberdef.find("briefdescription")
                deta = memberdef.find("detaileddescription")
                is_doc = _has_text_or_children(brief) or _has_text_or_children(deta)
                if mkind == "enum":
                    for ev in memberdef.findall("enumvalue"):
                        ev_brief = ev.find("briefdescription")
                        ev_deta = ev.find("detaileddescription")
                        if not (
                            _has_text_or_children(ev_brief)
                            or _has_text_or_children(ev_deta)
                        ):
                            is_doc = False
                if is_doc:
                    documented += 1
                else:
                    mname = memberdef.find("name")
                    print(
                        f"Undocumented member: {mname.text if mname is not None else 'unknown'}"
                    )

    if total == 0:
        return 100.0
    return (documented / float(total)) * 100.0


def get_color(pct: float) -> str:
    """Return shields.io color for coverage percentage."""
    if pct >= 90.0:
        return "brightgreen"
    if pct >= 75.0:
        return "yellow"
    if pct >= 50.0:
        return "orange"
    return "red"


def update_readme(test_cov: float, doc_cov: float) -> None:
    """Update Test Coverage and Doc Coverage badges in README.md."""
    if not os.path.exists("README.md"):
        with open("README.md", "w", encoding="utf-8") as fh:
            fh.write("# c-frontend-core\n\n")

    with open("README.md", "r", encoding="utf-8") as fh:
        content = fh.read()

    test_shield = (
        f"![Test Coverage](https://img.shields.io/badge/Test_Coverage-"
        f"{test_cov:.1f}%25-{get_color(test_cov)})"
    )
    doc_shield = (
        f"![Doc Coverage](https://img.shields.io/badge/Doc_Coverage-"
        f"{doc_cov:.1f}%25-{get_color(doc_cov)})"
    )

    test_pat = (
        r"!\[Test Coverage\]\(https://img\.shields\.io/badge/Test_Coverage-[^\)]+\)"
    )
    doc_pat = r"!\[Doc Coverage\]\(https://img\.shields\.io/badge/Doc_Coverage-[^\)]+\)"

    if re.search(test_pat, content):
        content = re.sub(test_pat, test_shield, content)
    if re.search(doc_pat, content):
        content = re.sub(doc_pat, doc_shield, content)

    if not re.search(test_pat, content) and not re.search(doc_pat, content):
        shields_line = f"{test_shield} {doc_shield}\n\n"
        content = shields_line + content

    with open("README.md", "w", encoding="utf-8") as fh:
        fh.write(content)


def main() -> int:
    """CLI entry point."""
    parser = argparse.ArgumentParser(description="Update coverage shields")
    parser.add_argument(
        "--build-dir",
        default="build_coverage",
        help="CMake build directory containing coverage .gcno/.gcda files",
    )
    parser.add_argument(
        "--check-100",
        action="store_true",
        help="Exit non-zero unless line, function, branch, and doc coverage are 100.0%%",
    )
    args = parser.parse_args()

    line_cov, func_cov, branch_cov = get_test_coverage(args.build_dir)
    doc_cov = get_doc_coverage()

    print(
        f"Coverage Summary -> Lines: {line_cov:.1f}%, Functions: {func_cov:.1f}%, "
        f"Branches: {branch_cov:.1f}%, Docs: {doc_cov:.1f}%"
    )

    if args.check_100 and (
        line_cov < 100.0 or func_cov < 100.0 or branch_cov < 100.0 or doc_cov < 100.0
    ):
        print("ERROR: Coverage below 100.0% gate!", file=sys.stderr)
        return 1

    update_readme(line_cov, doc_cov)
    return 0


if __name__ == "__main__":
    sys.exit(main())
