#!/usr/bin/env bash
# Upstream sync (.github/workflows/upstream-sync.yml). Expects the compared
# branch checked out with full history and `upstream/$UPSTREAM_BRANCH` fetched.
# Environment: UPSTREAM, UPSTREAM_BRANCH, BRANCH, LABEL, GH_TOKEN, GH_REPO.
# DRY_RUN=1 prints what would be pushed and the pull request text instead of
# pushing or calling gh (local testing); LIMIT shortens the commit list.
#
# The compared branch is only read: the workflow pushes `upstream-main` (an exact
# copy of upstream) and `upstream-sync-check` (a trial merge for CI), and the
# pull request from `upstream-main` is merged by a person.
set -euo pipefail

mirror=upstream-main
check=upstream-sync-check
upstream_ref="upstream/$UPSTREAM_BRANCH"
dry=${DRY_RUN:-0}
base=$(git rev-parse HEAD) # The compared branch's tip; the trial merge moves HEAD.
head=$(git rev-parse "$upstream_ref")
behind=$(git rev-list --count "$base..$upstream_ref")
ahead=$(git rev-list --count "$upstream_ref..$base")
marker="<!-- upstream-head: $head -->"
echo "$BRANCH is $behind behind and $ahead ahead of $UPSTREAM:$UPSTREAM_BRANCH (${head:0:8})"

run() {
    if [ "$dry" = 1 ]; then
        echo "[dry run] $*"
        return 0
    fi
    "$@"
}

existing=""
if [ "$dry" != 1 ]; then
    existing=$(gh pr list --head "$mirror" --base "$BRANCH" --state open --limit 1 --json number --jq '.[0].number // empty')
fi

if [ "$behind" -eq 0 ]; then
    if [ -n "$existing" ]; then
        run gh pr close "$existing" --comment "$BRANCH already contains every commit of $UPSTREAM:$UPSTREAM_BRANCH (\`${head:0:8}\`)."
    fi
    # The trial merge is only useful while something is pending.
    if [ "$dry" = 1 ] || git ls-remote --exit-code --heads origin "$check" > /dev/null; then
        run git push origin --delete "$check"
    fi
    exit 0
fi

# 1. An exact copy of upstream: the pull request's head. Never the fork's commits.
run git push --force origin "$head:refs/heads/$mirror"

# 2. A trial merge on top of the compared branch, for CI and conflict detection.
#    It is never merged anywhere; the person merging the pull request makes the
#    real merge commit.
git config user.name "github-actions[bot]"
git config user.email "41898282+github-actions[bot]@users.noreply.github.com"
trial=""
conflicts=""
if git merge --no-ff --no-edit -m "Trial merge of $UPSTREAM $UPSTREAM_BRANCH (${head:0:8})" "$upstream_ref" > /dev/null 2>&1; then
    trial=$(git rev-parse HEAD)
    run git push --force origin "HEAD:refs/heads/$check"
    # Pushes made with the workflow token start no workflows; a dispatch does.
    run gh workflow run ci.yml --ref "$check"
    git reset --quiet --hard "$base"
else
    conflicts=$(git diff --name-only --diff-filter=U | sed 's/.*/- `&`/')
    git merge --abort
    if [ "$dry" = 1 ] || git ls-remote --exit-code --heads origin "$check" > /dev/null; then
        run git push origin --delete "$check"
    fi
fi

limit=${LIMIT:-150}
url="https://github.com/$UPSTREAM"
repo_url="https://github.com/${GH_REPO:-owner/fork}"
commits=$(git log --no-merges --max-count="$limit" --date=short \
    --format="- [\`%h\`]($url/commit/%H) %s (%an, %ad)" "$base..$upstream_ref")
shown=$(printf '%s\n' "$commits" | grep -c . || true)
total=$(git rev-list --no-merges --count "$base..$upstream_ref")
more=""
if [ "$total" -gt "$shown" ]; then
    more="- … and $((total - shown)) older commit(s): [full comparison]($url/compare/$(git merge-base "$base" "$upstream_ref")...$head)"
fi
# Upstream tags (releases) on commits the branch does not contain.
tags=$(git tag --merged "$upstream_ref" --no-merged "$base" --sort=-creatordate | head -n 20 |
    sed "s|.*|- [&]($url/releases/tag/&)|")

if [ -n "$trial" ]; then
    status="**Trial merge: clean.** CI was started on [\`$check\`]($repo_url/actions/workflows/ci.yml?query=branch%3A$check) (\`${trial:0:8}\`): \`$BRANCH\` with these commits merged. Check it before merging. The private-data tests (bots, retail maps) do not run in CI: run them locally after merging."
else
    status=$(printf '%s\n\n%s\n\n%s' \
        "**Trial merge: conflicts.** GitHub cannot merge this pull request; resolve it locally:" \
        "$conflicts" \
        "\`\`\`sh
git fetch upstream
git switch $BRANCH
git merge upstream/$UPSTREAM_BRANCH   # resolve, build, test
git push origin $BRANCH               # this pull request then closes as merged
\`\`\`")
fi

title="Merge $behind upstream commit(s) from $UPSTREAM"
body=$(cat <<EOF
$marker
Upstream [$UPSTREAM]($url) \`$UPSTREAM_BRANCH\` (head [\`${head:0:8}\`]($url/commit/$head)) has **$behind** commit(s) that \`$BRANCH\` does not contain; \`$BRANCH\` is $ahead commit(s) ahead.

$status

### New upstream commits (newest first, merges omitted)

$commits
$more
${tags:+
### Upstream tags not yet merged

$tags
}
---
Opened by the Upstream sync workflow. \`$mirror\` is an exact copy of upstream and is rewritten on every run; nothing is merged until someone merges this pull request. Use **Create a merge commit** (not squash or rebase), so later syncs see these commits as merged.
EOF
)

if [ -z "$existing" ]; then
    if [ "$dry" != 1 ]; then
        gh label create "$LABEL" --color 5319e7 --description "New commits in the upstream repository" 2>/dev/null || true
    fi
    run gh pr create --head "$mirror" --base "$BRANCH" --title "$title" --label "$LABEL" --body "$body"
    if [ "$dry" = 1 ]; then printf '%s\n' "$body"; fi
    exit 0
fi

previous=$(gh pr view "$existing" --json body --jq .body)
run gh pr edit "$existing" --title "$title" --body "$body"
# Editing does not notify anyone; a comment does, once per new upstream head.
if ! printf '%s' "$previous" | grep -qF "$marker"; then
    run gh pr comment "$existing" --body "Upstream moved to [\`${head:0:8}\`]($url/commit/$head): $behind commit(s) to merge. $(if [ -n "$trial" ]; then echo 'The trial merge is clean and CI was started.'; else echo 'The trial merge has conflicts.'; fi)"
fi
