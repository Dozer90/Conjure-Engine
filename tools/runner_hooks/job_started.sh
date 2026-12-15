#!/usr/bin/env bash
# The job-started hook of a self-hosted Linux runner (README.md beside it says how to install it). The runner runs it
# before the first step of every job, with the runner's own environment (its .env included) and the job's GITHUB_*
# and RUNNER_* variables, never the workflow's env. It refuses the job unless
#   - the actor who triggered it (GITHUB_TRIGGERING_ACTOR, else GITHUB_ACTOR) is in CONJURE_RUNNER_ALLOWED_ACTORS, the
#     logins the runner's .env lists, separated by commas or spaces, compared without regard to case; and
#   - a pull_request* event's head repository is the repository the job runs for (GITHUB_REPOSITORY).
# A missing variable, an empty list, a missing event file or a payload that is not a JSON object refuses. A failed hook
# only fails the job: a step whose if: is always() or failure() still runs. So a refusal also stops the runner's worker
# process, the nearest ancestor named Runner.Worker at most ANCESTOR_LEVELS levels up (its child, unless a launcher
# stands between them), which ends the job there. With --check the script prints its decision and exits 1 on a refusal
# without stopping anything (the tests; the runner passes no argument). Needs bash and python3; the runner starts it as
# bash -e <path>.
set -u
set -f
ANCESTOR_LEVELS=5

stop_worker() {
    local pid=$PPID level name reason="no Runner.Worker process is among the hook's $ANCESTOR_LEVELS nearest ancestors"
    for ((level = 1; level <= ANCESTOR_LEVELS; level++)); do
        if [ "$pid" -le 1 ] || ! name=$(cat "/proc/$pid/comm" 2>/dev/null); then
            break
        fi
        if [ "$name" = "Runner.Worker" ]; then
            if kill -KILL "$pid"; then
                echo "Stopped the runner's worker process ($pid)." >&2
                return
            fi
            reason="kill -KILL $pid failed"
            break
        fi
        pid=$(sed -n 's/^PPid:[[:space:]]*//p' "/proc/$pid/status" 2>/dev/null) && [ -n "$pid" ] || break
    done
    echo "WARNING: The runner's worker process was not stopped: $reason. Only the exit code refuses the job: a step" \
        "whose if: is always() or failure() still runs." >&2
}

refuse() {
    echo "Refused by the runner's job-started hook: $1" >&2
    if [ "$check_only" = false ]; then
        stop_worker
    fi
    exit 1
}

check_only=false
if [ "${1:-}" = "--check" ]; then
    check_only=true
fi

list="${CONJURE_RUNNER_ALLOWED_ACTORS:-}"
logins=(${list//,/ })
[ "${#logins[@]}" -gt 0 ] || refuse "CONJURE_RUNNER_ALLOWED_ACTORS names no one"
actor="${GITHUB_TRIGGERING_ACTOR:-${GITHUB_ACTOR:-}}"
[ -n "$actor" ] || refuse "no actor triggered the job"
[ -n "${GITHUB_REPOSITORY:-}" ] || refuse "GITHUB_REPOSITORY is not set"
[ -n "${GITHUB_EVENT_NAME:-}" ] || refuse "GITHUB_EVENT_NAME is not set"
[ -n "${GITHUB_EVENT_PATH:-}" ] && [ -f "$GITHUB_EVENT_PATH" ] || refuse "the job has no event file"
# The head repository of a pull request, empty when the payload names none; a payload that is not a JSON object fails.
head_repository=$(python3 -I -c '
import json, sys
with open(sys.argv[1], encoding="utf-8") as file:
    event = json.load(file)
if not isinstance(event, dict):
    sys.exit(1)
repository = ((event.get("pull_request") or {}).get("head") or {}).get("repo") or {}
print(repository.get("full_name") or "")
' "$GITHUB_EVENT_PATH") || refuse "the event payload cannot be read"

allowed=false
for login in "${logins[@]}"; do
    if [ "${login,,}" = "${actor,,}" ]; then
        allowed=true
    fi
done
[ "$allowed" = true ] || refuse "$actor may not run jobs on this runner"
case "$GITHUB_EVENT_NAME" in
    pull_request*)
        [ -n "$head_repository" ] && [ "${head_repository,,}" = "${GITHUB_REPOSITORY,,}" ] \
            || refuse "the pull request comes from ${head_repository:-an unknown repository}, not $GITHUB_REPOSITORY"
        ;;
esac
echo "The runner's job-started hook allows this job ($actor, $GITHUB_EVENT_NAME)."
