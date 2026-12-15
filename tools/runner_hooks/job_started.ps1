# The job-started hook of a self-hosted Windows runner (README.md beside it says how to install it); job_started.sh is
# its Linux twin and says what both check. The runner runs it with pwsh or Windows PowerShell before the first step of
# every job. It refuses the job unless the actor who triggered it (GITHUB_TRIGGERING_ACTOR, else GITHUB_ACTOR) is in
# CONJURE_RUNNER_ALLOWED_ACTORS, which the runner's .env sets, and unless a pull_request* event's head repository is
# GITHUB_REPOSITORY. Anything missing or unreadable refuses. A refusal stops the runner's worker process, the nearest
# ancestor named Runner.Worker at most $AncestorLevels levels up (its parent, unless a launcher stands between them),
# because a failed hook alone lets a step whose if: is always() or failure() run. With -Check the script prints its
# decision and exits 1 on a refusal without stopping anything (the tests; the runner passes no argument).
param([switch] $Check)

$ErrorActionPreference = 'Stop'
$AncestorLevels = 5

# The ID of the process that started process <Id>, or $null. PowerShell 7 knows a process's parent on every system;
# Windows PowerShell 5.1 asks WMI, which PowerShell 7 has no command for off Windows.
function Get-ParentProcessId([int] $Id) {
    if ($PSVersionTable.PSEdition -eq 'Core') {
        $parent = (Get-Process -Id $Id -ErrorAction SilentlyContinue).Parent
        if ($parent) { return $parent.Id }
        return $null
    }
    $process = Get-CimInstance -ClassName Win32_Process -Filter "ProcessId = $Id"
    if ($process) { return [int] $process.ParentProcessId }
    return $null
}

function Stop-RunnerWorker {
    $id = $PID
    for ($level = 1; $level -le $AncestorLevels; $level++) {
        $id = Get-ParentProcessId $id
        if (-not $id) { break }
        $process = Get-Process -Id $id -ErrorAction SilentlyContinue
        if (-not $process) { break }
        if ($process.ProcessName -eq 'Runner.Worker') {
            Stop-Process -Id $id -Force
            [Console]::Error.WriteLine("Stopped the runner's worker process ($id).")
            return
        }
    }
    throw "no Runner.Worker process is among the hook's $AncestorLevels nearest ancestors"
}

function Deny-RunnerJob([string] $Reason) {
    [Console]::Error.WriteLine("Refused by the runner's job-started hook: $Reason")
    if (-not $Check) {
        try {
            Stop-RunnerWorker
        } catch {
            [Console]::Error.WriteLine("WARNING: The runner's worker process was not stopped: " +
                "$($_.Exception.Message). Only the exit code refuses the job: a step whose if: is always() or " +
                'failure() still runs.')
        }
    }
    exit 1
}

try {
    $allowed = @("$env:CONJURE_RUNNER_ALLOWED_ACTORS" -split '[,\s]+' | Where-Object { $_ })
    if ($allowed.Count -eq 0) { Deny-RunnerJob 'CONJURE_RUNNER_ALLOWED_ACTORS names no one' }
    $actor = if ($env:GITHUB_TRIGGERING_ACTOR) { $env:GITHUB_TRIGGERING_ACTOR } else { $env:GITHUB_ACTOR }
    if (-not $actor) { Deny-RunnerJob 'no actor triggered the job' }
    if (-not $env:GITHUB_REPOSITORY) { Deny-RunnerJob 'GITHUB_REPOSITORY is not set' }
    if (-not $env:GITHUB_EVENT_NAME) { Deny-RunnerJob 'GITHUB_EVENT_NAME is not set' }
    if (-not $env:GITHUB_EVENT_PATH -or -not (Test-Path -LiteralPath $env:GITHUB_EVENT_PATH -PathType Leaf)) {
        Deny-RunnerJob 'the job has no event file'
    }
    # The payload must be one JSON object; PowerShell 7 would unroll a top-level array, so its first character counts.
    $payload = $null
    try {
        $text = Get-Content -Raw -LiteralPath $env:GITHUB_EVENT_PATH -Encoding UTF8
        if ($text -and $text.TrimStart().StartsWith('{')) { $payload = $text | ConvertFrom-Json }
    } catch {
        $payload = $null
    }
    if ($payload -isnot [System.Management.Automation.PSCustomObject]) {
        Deny-RunnerJob 'the event payload cannot be read'
    }

    # -notcontains and -ne compare without regard to case, as GitHub does for logins and repository names.
    if ($allowed -notcontains $actor) { Deny-RunnerJob "$actor may not run jobs on this runner" }
    if ($env:GITHUB_EVENT_NAME -like 'pull_request*') {
        $head = $payload.pull_request.head.repo.full_name
        if (-not $head -or $head -ne $env:GITHUB_REPOSITORY) {
            $from = if ($head) { $head } else { 'an unknown repository' }
            Deny-RunnerJob "the pull request comes from $from, not $env:GITHUB_REPOSITORY"
        }
    }
    Write-Output "The runner's job-started hook allows this job ($actor, $env:GITHUB_EVENT_NAME)."
    exit 0
} catch {
    Deny-RunnerJob "the hook failed: $($_.Exception.Message)"
}
