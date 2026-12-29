"""Prepend current build metadata while preserving the release description."""

import argparse
import re
import sys


START = "<!-- flon-release-build:start -->"
END = "<!-- flon-release-build:end -->"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("commit")
    parser.add_argument("updated_at")
    parser.add_argument("actions_url")
    parser.add_argument("--platform", required=True, choices=["Ubuntu 22.04 x86_64", "macOS"])
    args = parser.parse_args()

    body = sys.stdin.read()
    entries = {}
    if body.startswith(START + "\n"):
        metadata, separator, body = body.partition(END)
        if not separator:
            parser.error("release build metadata has no closing marker")

        for line in metadata.splitlines():
            for platform in ("Ubuntu 22.04 x86_64", "macOS"):
                if line.startswith(f"- **{platform}** "):
                    entries[platform] = line

    commit = args.commit
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        parser.error("expected a full Git commit ID")

    entries[args.platform] = (
        f"- **{args.platform}** · Commit `{commit}` · Assets updated {args.updated_at} "
        f"· [GitHub Actions]({args.actions_url})"
    )
    print(START)
    print("## Platform builds\n")
    for platform in sorted(entries):
        print(entries[platform])
    print(END)
    if body.strip():
        print()
        print(body.strip("\n"))


if __name__ == "__main__":
    main()
