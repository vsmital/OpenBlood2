#!/usr/bin/env bash
# Upstream watch (.github/workflows/upstream-watch.yml). Expects the compared
# branch checked out with full history and `upstream/$UPSTREAM_BRANCH` fetched.
# Environment: UPSTREAM, UPSTREAM_BRANCH, BRANCH, LABEL, GH_TOKEN, GH_REPO.
# DRY_RUN=1 prints the issue text instead of calling gh (local testing).
set -euo pipefail

upstream_ref="upstream/$UPSTREAM_BRANCH"
head=$(git rev-parse "$upstream_ref")
behind=$(git rev-list --count "HEAD..$upstream_ref")
ahead=$(git rev-list --count "$upstream_ref..HEAD")
marker="<!-- upstream-head: $head -->"
title="Upstream $UPSTREAM has $behind new commit(s) on $UPSTREAM_BRANCH"
echo "$BRANCH is $behind behind and $ahead ahead of $UPSTREAM:$UPSTREAM_BRANCH (${head:0:8})"

gh_issue() {
    if [ "${DRY_RUN:-0}" = 1 ]; then
        echo "[dry run] gh $*"
        return 0
    fi
    gh "$@"
}

existing=""
if [ "${DRY_RUN:-0}" != 1 ]; then
    existing=$(gh issue list --label "$LABEL" --state open --limit 1 --json number --jq '.[0].number // empty')
fi

if [ "$behind" -eq 0 ]; then
    if [ -n "$existing" ]; then
        gh_issue issue close "$existing" --comment "$BRANCH now contains every commit of $UPSTREAM:$UPSTREAM_BRANCH (\`${head:0:8}\`)."
    fi
    exit 0
fi

limit=${LIMIT:-150} # LIMIT: for testing the truncated list.
url="https://github.com/$UPSTREAM"
commits=$(git log --no-merges --max-count="$limit" --date=short \
    --format="- [\`%h\`]($url/commit/%H) %s (%an, %ad)" "HEAD..$upstream_ref")
shown=$(printf '%s\n' "$commits" | grep -c . || true)
total=$(git rev-list --no-merges --count "HEAD..$upstream_ref")
more=""
if [ "$total" -gt "$shown" ]; then
    more="- … and $((total - shown)) older commit(s): [full comparison]($url/compare/$(git merge-base HEAD "$upstream_ref")...$head)"
fi
# Upstream tags (releases) on commits the branch does not contain.
tags=$(git tag --merged "$upstream_ref" --no-merged HEAD --sort=-creatordate | head -n 20 |
    sed "s|.*|- [&]($url/releases/tag/&)|")

body=$(cat <<EOF
$marker
\`$BRANCH\` is **$behind** commit(s) behind [$UPSTREAM]($url) \`$UPSTREAM_BRANCH\` (head [\`${head:0:8}\`]($url/commit/$head)) and $ahead ahead.

### New upstream commits (newest first, merges omitted)

$commits
$more
${tags:+
### Upstream tags not yet merged

$tags
}
### Merge them

\`\`\`sh
git fetch upstream
git switch $BRANCH
git merge upstream/$UPSTREAM_BRANCH
\`\`\`

This issue is updated once a day and closed automatically when \`$BRANCH\` contains everything.
EOF
)

if [ -z "$existing" ]; then
    if [ "${DRY_RUN:-0}" != 1 ]; then
        gh label create "$LABEL" --color 5319e7 --description "New commits in the upstream repository" 2>/dev/null || true
    fi
    gh_issue issue create --title "$title" --label "$LABEL" --body "$body"
    exit 0
fi

previous=$(gh issue view "$existing" --json body --jq .body)
gh_issue issue edit "$existing" --title "$title" --body "$body"
# Editing does not notify anyone; a comment does, once per new upstream head.
if ! printf '%s' "$previous" | grep -qF "$marker"; then
    gh_issue issue comment "$existing" --body "Upstream moved to [\`${head:0:8}\`]($url/commit/$head): $behind commit(s) to merge."
fi
