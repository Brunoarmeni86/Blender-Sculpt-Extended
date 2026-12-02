# Windows PowerShell 5.1: native stderr is not a PowerShell exception.
# Preserve native logs and decide success only from the actual exit code.
function Invoke-T12NativeProcess {
    param([string]$FilePath,[string]$ArgumentLine,[string]$LogBase,[switch]$Live)
    $stdout = $LogBase + '.log'
    $stderr = $LogBase + '.stderr.log'
    Write-Host "Running $FilePath; stdout: $stdout; stderr: $stderr"
    $process = Start-Process -FilePath $FilePath -ArgumentList $ArgumentLine -NoNewWindow -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr -ErrorAction Stop
    if (!$Live) {
        $process.WaitForExit()
        return [int]$process.ExitCode
    }
    # Tail the exact redirected streams without routing stderr through
    # PowerShell's error pipeline. Raw files remain the authoritative logs.
    $readers = @()
    try {
        foreach ($path in @($stdout,$stderr)) {
            $stream = [IO.File]::Open($path,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
            $readers += [IO.StreamReader]::new($stream,[Text.Encoding]::Default,$true)
        }
        do {
            foreach ($reader in $readers) {
                while ($null -ne ($line = $reader.ReadLine())) { Write-Host $line }
            }
            if (!$process.HasExited) { Start-Sleep -Milliseconds 250 }
        } while (!$process.HasExited)
        $process.WaitForExit()
        foreach ($reader in $readers) {
            while ($null -ne ($line = $reader.ReadLine())) { Write-Host $line }
        }
    } finally {
        foreach ($reader in $readers) { $reader.Dispose() }
        $process.WaitForExit()
    }
    return [int]$process.ExitCode
}
