#!/usr/bin/env bash
# Fails unless HEAD is on master and the app version matches the release tag, such as fw-v1.2.3.
set -euo pipefail
cd "$(dirname "$0")/.."
tag=${1:?usage: check-release.sh TAG}

git merge-base --is-ancestor HEAD origin/master || {
  echo "::error::$tag is not on master. Delete the release and its tag, merge the version bump, then tag master."
  exit 1
}
app="$(python3 -c 'import json; print(json.load(open("mobile/app.json"))["expo"]["version"])')"
[[ "fw-v$app" == "$tag" ]] || {
  echo "::error::$tag does not match app version $app in mobile/app.json."
  exit 1
}
