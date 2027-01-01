"""Preview the next stable patch or dispatch it after a verified PR merge."""

import argparse
import re
import subprocess
import sys


REPO = "luboshl/bedrock-local-toolkit"
WORKFLOW = "create-release-tag.yml"


def gh(*args):
    return subprocess.run(
        ["gh", *args], check=True, stdout=subprocess.PIPE, encoding="utf-8"
    ).stdout.strip()


def query(path, expression):
    return gh("api", "--hostname", "github.com", f"repos/{REPO}/{path}", "--jq", expression)


def next_version(tag):
    match = re.fullmatch(r"v([0-9]+\.[0-9]+)\.([0-9]+)", tag)
    if not match:
        raise ValueError(f"Expected a stable vMAJOR.MINOR.PATCH release, got {tag!r}.")
    return f"{match[1]}.{int(match[2]) + 1}"


def run(head=None, dispatch=False, expected_base=None, expected_merge=None, expected_version=None):
    pins = (expected_base, expected_merge, expected_version)
    if any(value is not None for value in pins) and not (head and all(pins)):
        raise ValueError("Provide the head, base, merge SHA and preview version together.")
    if dispatch and not head:
        raise ValueError("Dispatch requires the merged PR head SHA.")
    if head and not re.fullmatch(r"[0-9a-f]{40}", head):
        raise ValueError("Provide the full PR head SHA.")

    latest = query("releases/latest", ".tag_name")
    version = next_version(latest)
    if expected_version and version != expected_version:
        raise ValueError("The preview version changed.")
    print(f"Latest release: {latest}. Requested version: {version}.", flush=True)
    if query(f"actions/workflows/{WORKFLOW}", ".state") != "active":
        raise ValueError("Create Release Tag is inactive.")
    refs = query(f"git/matching-refs/tags/v{version}", ".[].ref")
    if f"refs/tags/v{version}" in refs.splitlines():
        raise ValueError(f"Tag v{version} already exists. Check the previous run.")

    if not head:
        return
    merge = query(
        "commits/main",
        "select((.parents | length) == 2) | [.sha, .parents[0].sha, .parents[1].sha] | @tsv",
    ).split()
    if len(merge) != 3 or merge[2] != head:
        raise ValueError("The tip of main is not the expected PR merge.")
    sha, base, _ = merge
    if expected_merge and (sha, base) != (expected_merge, expected_base):
        raise ValueError("Unexpected merge commit or first parent.")
    print(f"Merge commit: {sha}", flush=True)
    if query(f"compare/{latest}...{sha}", ".status") != "ahead":
        raise ValueError(f"The merge must be newer than release {latest}.")
    if dispatch:
        result = gh(
            "workflow", "run", WORKFLOW, "--repo", f"github.com/{REPO}",
            "--ref", "main", "-f", f"version={version}",
        )
        print(result or f"Dispatch accepted. Check https://github.com/{REPO}/actions/workflows/{WORKFLOW}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--head", help="Verify the merged PR head against main")
    parser.add_argument("--expected-base", help="Pre-merge main SHA")
    parser.add_argument("--expected-merge", help="Confirmed PR merge SHA")
    parser.add_argument("--expected-version", help="Numeric patch version from preview")
    parser.add_argument("--dispatch", action="store_true", help="Start Create Release Tag")
    args = parser.parse_args()
    try:
        run(args.head, args.dispatch, args.expected_base, args.expected_merge, args.expected_version)
    except (ValueError, subprocess.CalledProcessError, OSError) as error:
        sys.exit(str(error))
