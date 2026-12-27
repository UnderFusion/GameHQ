# Refuses to package a tree that differs from its commit. The published source
# archive is exported from the commit while the binaries come from the working
# tree, so any difference would ship a program its source offer does not match.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Root
)

$ErrorActionPreference = 'Stop'
$changes = @(& git -C $Root status --porcelain --untracked-files=all)
if ($LASTEXITCODE -ne 0) { throw "Cannot read the source state of $Root" }
if ($changes.Count -gt 0) {
    $shown = @($changes | Select-Object -First 20)
    if ($changes.Count -gt $shown.Count) { $shown += "... and $($changes.Count - $shown.Count) more" }
    throw ("Packaging requires a clean tree: commit, remove or ignore these files first.`n" +
        ($shown -join "`n"))
}
Write-Host "[source] $Root matches its commit"
