$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$temp = [IO.Path]::GetTempPath()
$reader = [IO.BinaryReader]::new([Console]::OpenStandardInput())
$id = $reader.ReadBytes(16)
if ($id.Length -ne 16) { throw 'Incomplete capture session ID.' }
$name = 'audio-relay-' + [BitConverter]::ToString($id).Replace('-', '').ToLowerInvariant()
$path = [IO.Path]::Combine($temp, "$name.exe")
$stage = [IO.Path]::Combine($env:USERPROFILE, "$name.upload")
$operation = $reader.ReadByte()
if ($operation -eq 0) {
    [IO.File]::Delete($stage)
    for ($attempt = 1; $attempt -le 4; $attempt++) {
        foreach ($running in Get-Process -Name $name -ErrorAction SilentlyContinue) {
            if ($running.Path -ne $path) { continue }
            try { $running.Kill() } catch { if (!$running.HasExited) { throw } }
            $running.WaitForExit()
        }
        try {
            [IO.File]::Delete($path)
            break
        } catch [IO.IOException] {
            if ($attempt -eq 4) { throw }
            Start-Sleep -Milliseconds 100
        }
    }
    return
}
if ($operation -ne 1) { throw 'Invalid capture session operation.' }
$process = $null
try {
    # An interrupted Windows SSH session may have skipped its cleanup.
    $cutoff = [DateTime]::UtcNow.AddMinutes(-15)
    Get-ChildItem -LiteralPath $temp -Filter 'audio-relay-*.exe' -File | Where-Object {
        $_.Name -cmatch '^audio-relay-[0-9a-f]{32}\.exe$' -and $_.LastWriteTimeUtc -lt $cutoff
    } | Remove-Item -ErrorAction SilentlyContinue
    Get-ChildItem -LiteralPath $env:USERPROFILE -Filter 'audio-relay-*.upload' -File | Where-Object {
        $_.Name -cmatch '^audio-relay-[0-9a-f]{32}\.upload$' -and $_.LastWriteTimeUtc -lt $cutoff
    } | Remove-Item -ErrorAction SilentlyContinue

    [IO.File]::Move($stage, $path)

    $start = [Diagnostics.ProcessStartInfo]::new($path)
    $start.UseShellExecute = $false
    $start.RedirectStandardInput = $true
    $process = [Diagnostics.Process]::Start($start)
    $process.StandardInput.Close()
    $process.WaitForExit()
} finally {
    try {
        if ($null -ne $process) {
            if (!$process.HasExited) {
                try { $process.Kill() } catch { if (!$process.HasExited) { throw } }
            }
            $process.WaitForExit()
            $process.Dispose()
        }
    } finally {
        [IO.File]::Delete($path)
        [IO.File]::Delete($stage)
    }
}
