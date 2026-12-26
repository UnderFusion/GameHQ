# Proves that packaging refuses a tree that differs from its commit. Works on a
# temporary repository only; nothing is built, signed or published.
#
#   powershell -ExecutionPolicy Bypass -File packaging\test-clean-source.ps1

[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$guard = Join-Path $PSScriptRoot 'assert-clean-source.ps1'
$repo = Join-Path ([System.IO.Path]::GetTempPath()) "gamehq-clean-source-$([guid]::NewGuid().ToString('N'))"

function Assert-True([bool]$Condition, [string]$Message) {
    if (-not $Condition) { throw "[clean-source] $Message" }
}

function Get-Failure([scriptblock]$Action) {
    try { & $Action | Out-Null } catch { return $_.Exception.Message }
    return ''
}

function Invoke-Git {
    & git -C $repo -c user.name=test -c user.email=test@example.invalid `
        -c commit.gpgsign=false -c core.autocrlf=false @args
    if ($LASTEXITCODE -ne 0) { throw "[clean-source] git $args failed" }
}

function Set-RepoFile([string]$Path, [string]$Content) {
    $target = Join-Path $repo $Path
    New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
    [System.IO.File]::WriteAllText($target, $Content)
}

New-Item -ItemType Directory -Path $repo | Out-Null
try {
    # The real entry points, in a repository just complete enough to reach them.
    foreach ($name in @('assert-clean-source.ps1', 'make-dist.ps1', 'prepare-source.ps1',
            'resolve-build-directory.ps1', 'resolve-qt.ps1', 'distribution-identity.psd1')) {
        Set-RepoFile "packaging/$name" ([System.IO.File]::ReadAllText((Join-Path $PSScriptRoot $name)))
    }
    Set-RepoFile 'packaging/minimum-updater-version.txt' "1.0.0`n"
    Set-RepoFile 'VERSION' "1.0.0`n"
    Set-RepoFile '.gitignore' "dist/`nout/`n"
    foreach ($name in @('CMakeLists.txt', 'LICENSE', 'README.md', 'docs/dev-setup.md')) {
        Set-RepoFile $name "content`n"
    }
    Invoke-Git init --quiet
    Invoke-Git add --all
    Invoke-Git commit --quiet -m initial

    Set-RepoFile 'out/build.txt' 'ignored build output'
    Set-RepoFile 'dist/releases/previous.txt' 'previous release'
    $makeDist = { & (Join-Path $repo 'packaging\make-dist.ps1') -TrustMode unsigned-beta }
    $prepareSource = { & (Join-Path $repo 'packaging\prepare-source.ps1') }
    $previous = Join-Path $repo 'dist\releases\previous.txt'
    $archive = Join-Path $repo 'dist\releases\GameHQ-1.0.0-source.zip'

    $cases = [ordered]@{
        'modified file' = @('README.md', { Set-RepoFile 'README.md' "edited`n" })
        'staged file' = @('README.md', { Set-RepoFile 'README.md' "edited`n"; Invoke-Git add README.md })
        'deleted file' = @('LICENSE', { Remove-Item -LiteralPath (Join-Path $repo 'LICENSE') })
        'untracked file' = @('src/New.cpp', { Set-RepoFile 'src/New.cpp' 'new' })
    }
    foreach ($case in $cases.GetEnumerator()) {
        $file, $change = $case.Value
        & $change
        foreach ($entry in @({ & $guard -Root $repo }, $prepareSource, $makeDist)) {
            $failure = Get-Failure $entry
            Assert-True ($failure -like '*requires a clean tree*' -and $failure -like "*$file*") `
                "$($case.Key): expected a refusal naming $file, got '$failure' from $entry"
        }
        Assert-True (-not (Test-Path -LiteralPath $archive)) "$($case.Key): a source archive was written"
        Assert-True (Test-Path -LiteralPath $previous) "$($case.Key): earlier artifacts were deleted"
        Invoke-Git reset --quiet --hard
        Invoke-Git clean --quiet -d --force
    }

    # A clean tree with ignored output passes, and the archive really is written.
    $failure = Get-Failure $prepareSource
    Assert-True ($failure -eq '') "a clean tree was refused: $failure"
    Assert-True (Test-Path -LiteralPath $archive -PathType Leaf) 'a clean tree produced no source archive'
    $failure = Get-Failure $makeDist
    Assert-True ($failure -notlike '*requires a clean tree*') "make-dist refused a clean tree: $failure"

    # A folder without any commit cannot be matched to a source revision.
    $failure = Get-Failure { & $guard -Root (Join-Path $repo 'missing') }
    Assert-True ($failure -like '*Cannot read the source state*') `
        "an unreadable repository was accepted: '$failure'"
} finally {
    Remove-Item -LiteralPath $repo -Recurse -Force
}

Write-Host '[clean-source] all checks passed'
exit 0
