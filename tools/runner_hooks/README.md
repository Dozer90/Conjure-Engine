# Job-started hook of the self-hosted runners

The self-hosted runners run only their owner's jobs. `job_started.sh` (Linux) and `job_started.ps1` (Windows) are a
GitHub Actions job-started hook: the runner runs it before the first step of every job, and it ends the job unless the
actor who triggered it is on the runner's allow-list and, for a pull request, the pull request comes from the
repository itself. No workflow file can turn it off: the hook and its list live on the runner, and a refused job is
stopped before any of its steps or its actions' code runs. The hook runs also for a job cancelled before it, and the
container actions, job containers and service containers a job names are pulled, built and started only after it.
`job_started.sh` explains the checks; `tools/tests/test_runner_hooks.py` (CTest `ci.runner_hook`) tests them.

## Install it on each runner

1. Copy the script for the runner's system into a folder outside the runner's folder, where no job writes, on a path
   without spaces or quotes (the runner puts the path into the shell's command line as it is). A copy that a browser
   downloaded on Windows needs `Unblock-File` first. The Linux script needs bash and python3.
2. Add two lines to the `.env` file in the runner's folder:

   ```text
   ACTIONS_RUNNER_HOOK_JOB_STARTED=<the absolute path of the copied script>
   CONJURE_RUNNER_ALLOWED_ACTORS=<your GitHub login>
   ```

   More logins are separated by commas.
3. Restart the runner (its service, or `run.cmd` / `run.sh`): it reads `.env` only when it starts.

The shells the runner finds on its PATH (bash; pwsh, else powershell) must be the programs themselves, not launchers
that start them: a refusal stops the runner's worker process, which the hook looks for at most five processes up.

When a script here changes, copy it again; the runner needs no restart for that.

## Check it once

1. On each runner, set `CONJURE_RUNNER_ALLOWED_ACTORS` to a login that is not yours and restart the runner.
2. Start one CI run by hand (Actions, CI, Run workflow).
3. Every job must end without running a step of its own, failed or with its runner lost. Where GitHub kept the
   "Set up runner" output, it shows the hook's refusal and the line "Stopped the runner's worker process". A line that
   says no Runner.Worker process is among the hook's nearest ancestors means a launcher stands in the way: fix the
   PATH and check again.
4. Put your login back in `CONJURE_RUNNER_ALLOWED_ACTORS` and restart the runner.
