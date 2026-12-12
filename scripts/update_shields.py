#!/usr/bin/env python3
"""Update README.md with test and documentation coverage shields.

Verifies Doxygen XML symbol coverage and gcovr line, function, and branch
coverage across `include/cfc/` and `src/`.
"""

import argparse
import glob
import os
import re
import subprocess
import sys
import xml.etree.ElementTree as ET
from typing import Any, List, Tuple


def run_cmd(cmd: List[str], **kwargs: Any) -> None:
    """Run a shell command and raise on non-zero exit."""
    print(f"Running: {' '.join(cmd)}")
    subprocess.check_call(cmd, **kwargs)


def ensure_coverage_data(build_dir: str) -> None:
    """Configure, build, and run tests with coverage enabled."""
    env = os.environ.copy()
    env["ASAN_OPTIONS"] = "allocator_may_return_null=1"
    run_cmd(
        [
            "cmake",
            "-B",
            build_dir,
            "-S",
            ".",
            "-DBUILD_TESTING=ON",
            "-DCFC_ENABLE_COVERAGE=ON",
        ],
        env=env,
    )
    run_cmd(["cmake", "--build", build_dir, "--parallel"], env=env)
    run_cmd(
        ["ctest", "--test-dir", build_dir, "--output-on-failure", "--timeout", "120"],
        env=env,
    )


def get_test_coverage(build_dir: str) -> Tuple[float, float, float]:
    """Calculate (line_pct, func_pct, branch_pct) test coverage via gcovr."""
    if not os.path.isdir(build_dir):
        ensure_coverage_data(build_dir)

    gcovr_cmd = [
        "gcovr",
        "-s",
        "-r",
        ".",
        "--object-directory",
        build_dir,
        "-f",
        "src/.*",
        "-f",
        "include/.*",
    ]
    result = subprocess.run(gcovr_cmd, capture_output=True, text=True)
    if result.returncode != 0 or "(0 out of " in result.stdout:
        ensure_coverage_data(build_dir)
        result = subprocess.run(gcovr_cmd, capture_output=True, text=True)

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
    run_cmd(["doxygen", "Doxyfile"], cwd="docs")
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

    test_pat = r"!\[Test Coverage\]\(https://img\.shields\.io/badge/Test_Coverage-[^\)]+\)"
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
        help="Exit non-zero unless line, function, branch, and doc coverage are 100.0%",
    )
    args = parser.parse_args()

    line_cov, func_cov, branch_cov = get_test_coverage(args.build_dir)
    doc_cov = get_doc_coverage()

    print(
        f"Coverage Summary -> Lines: {line_cov:.1f}%, Functions: {func_cov:.1f}%, "
        f"Branches: {branch_cov:.1f}%, Docs: {doc_cov:.1f}%"
    )
    update_readme(line_cov, doc_cov)

    if args.check_100:
        if (
            line_cov < 100.0
            or func_cov < 100.0
            or branch_cov < 100.0
            or doc_cov < 100.0
        ):
            print("ERROR: Coverage below 100.0% gate!", file=sys.stderr)
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
