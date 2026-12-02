function Resolve-GameHQNinja {
    [CmdletBinding()]
    param(
        [string]$NinjaPath = '',
        [string]$RepositoryRoot = ''
    )

    if ([string]::IsNullOrWhiteSpace($RepositoryRoot)) {
        $RepositoryRoot = [System.IO.Path]::GetFullPath(
            (Split-Path -Parent $PSScriptRoot))
    } else {
        $RepositoryRoot = [System.IO.Path]::GetFullPath($RepositoryRoot)
    }

    function Resolve-Candidate([string]$Candidate, [string]$SourceLabel) {
        $candidatePath = if ([System.IO.Path]::IsPathRooted($Candidate)) {
            [System.IO.Path]::GetFullPath($Candidate)
        } else {
            [System.IO.Path]::GetFullPath((Join-Path $RepositoryRoot $Candidate))
        }
        if (-not (Test-Path -LiteralPath $candidatePath -PathType Leaf)) {
            throw "$SourceLabel does not point to a Ninja executable: $candidatePath"
        }
        return (Resolve-Path -LiteralPath $candidatePath).Path
    }

    if (-not [string]::IsNullOrWhiteSpace($NinjaPath)) {
        return Resolve-Candidate $NinjaPath '-NinjaPath'
    }
    if (-not [string]::IsNullOrWhiteSpace($env:NINJA_EXE)) {
        return Resolve-Candidate $env:NINJA_EXE 'NINJA_EXE'
    }

    # Repository copies before PATH, so a developer checkout (start.bat) builds
    # with the pinned copy from packaging\bootstrap-ninja.ps1, then the older
    # unversioned tools\ninja.exe, rather than whichever ninja is on PATH.
    $toolchain = Import-PowerShellDataFile (Join-Path $PSScriptRoot 'ninja-toolchain.psd1')
    foreach ($relative in @("tools\Ninja\$($toolchain.Version)\ninja.exe", 'tools\ninja.exe')) {
        $developerFallback = Join-Path $RepositoryRoot $relative
        if (Test-Path -LiteralPath $developerFallback -PathType Leaf) {
            return (Resolve-Path -LiteralPath $developerFallback).Path
        }
    }

    # A clean source tree has no tools\ directory: use whatever is on PATH.
    $pathCommand = Get-Command ninja -CommandType Application -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($pathCommand) {
        return [System.IO.Path]::GetFullPath($pathCommand.Source)
    }

    throw ('Ninja executable was not found. Pass -NinjaPath, set NINJA_EXE, ' +
        'add ninja to PATH, or run packaging\bootstrap-ninja.ps1 to install ' +
        "the pinned tools\Ninja\$($toolchain.Version)\ninja.exe.")
}
