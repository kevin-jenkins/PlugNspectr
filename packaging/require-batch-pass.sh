#!/usr/bin/env bash
# A release tag must point at a main commit whose batch check passed: both
# "Unit tests" (Windows suites + release build) and "macOS unit tests" ran on
# main at exactly this commit and succeeded. The batch check runs by hand on
# main (README: Contributing), never per pull request, so without this a tag
# on a commit merged after the last batch would ship untested.
#
# Usage: require-batch-pass.sh <commit sha>   (needs GH_TOKEN, GITHUB_REPOSITORY)
set -euo pipefail
sha="${1:?commit sha}"
missing=0
for wf in tests.yml macos-tests.yml; do
  n=$(gh api "repos/$GITHUB_REPOSITORY/actions/workflows/$wf/runs?head_sha=$sha&branch=main&status=success&per_page=1" --jq '.total_count')
  if [ "$n" -gt 0 ]; then
    echo "$wf passed on main at $sha"
  else
    echo "::error::$wf has no passing run on main at $sha. Run the batch check first: gh workflow run $wf --ref main"
    missing=1
  fi
done
exit $missing
