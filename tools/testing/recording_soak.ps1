# Read-only observer. Use one isolated GameHQ instance and its active replay profile.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][int]$ProcessId,
    [Parameter(Mandatory)][string]$ReplayProfile,
    [Parameter(Mandatory)][string]$OutputFile,
    [Parameter(Mandatory)][string]$Build,
    [Parameter(Mandatory)][string]$Workload,
    [ValidateRange(8,24)][int]$Hours = 8,
    [ValidateRange(10,300)][int]$MaxGapSeconds = 30
)
$ErrorActionPreference = 'Stop'
$app = Get-Process -Id $ProcessId
if ($app.ProcessName -ne 'GameHQ') { throw 'Expected GameHQ' }
$hardware = @(Get-CimInstance Win32_Processor | ForEach-Object Name) +
            @(Get-CimInstance Win32_VideoController | ForEach-Object { "$($_.Name) $($_.DriverVersion)" })
$clock = [Diagnostics.Stopwatch]::StartNew()
$out = [IO.StreamWriter]::new([IO.File]::Open($OutputFile, 'CreateNew', 'Write', 'Read'))
$out.AutoFlush = $true
try {
    $out.WriteLine((@{build=$Build; workload=$Workload; hardware=$hardware; hours=$Hours; gap=$MaxGapSeconds} | ConvertTo-Json -Compress))
    $previous = $null
    $lastChange = 0
    $lastSample = 0
    do {
        $app.Refresh()
        if ($app.HasExited) { throw 'GameHQ exited' }
        $file = Get-ChildItem -LiteralPath $ReplayProfile -File -Filter '*_clip.mp4' |
            Where-Object { $_.Length -gt 0 -and -not ($_.Attributes -band [IO.FileAttributes]::ReparsePoint) } |
            Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
        $now = $clock.Elapsed.TotalSeconds
        if ($now - $lastSample -gt $MaxGapSeconds) { throw 'Observation interrupted' }
        $lastSample = $now
        if ($now - $lastChange -gt $MaxGapSeconds) { throw 'Replay segments stopped rotating' }
        if ($file -and $file.Name -ne $previous) {
            $previous = $file.Name
            $lastChange = $now
        }
        $gpu = $null
        try {
            $mem = @(Get-CimInstance Win32_PerfFormattedData_GPUPerformanceCounters_GPUProcessMemory -ErrorAction Stop |
                Where-Object { $_.Name -like "pid_$($ProcessId)_*" })
            if ($mem.Count -and $null -ne $mem[0].TotalCommitted) {
                $gpu = ($mem | Measure-Object TotalCommitted -Sum).Sum / 1MB
            }
        } catch { $gpu = $null }
        $out.WriteLine((@{seconds=$now; privateMiB=$app.PrivateMemorySize64/1MB; handles=$app.HandleCount
            threads=$app.Threads.Count; gpuMiB=$gpu; cpuSeconds=$app.CPU; rotation=$lastChange} | ConvertTo-Json -Compress))
        if ($now -ge 3600*$Hours) { break }
        Start-Sleep -Seconds 5
    } while ($true)
} finally { $out.Dispose() }
python "$PSScriptRoot/gameplay_budget.py" $OutputFile
exit $LASTEXITCODE
