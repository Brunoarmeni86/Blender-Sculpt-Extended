# Windows PowerShell 5.1: native stderr is not a PowerShell exception.
# Preserve independent logs and use the owning process's real exit code.
function Invoke-T12NativeProcess {
    param([string]$FilePath,[string]$ArgumentLine,[string]$LogBase,[switch]$Live)
    $stdout = $LogBase + '.log'
    $stderr = $LogBase + '.stderr.log'
    Write-Host "Running $FilePath; stdout: $stdout; stderr: $stderr"
    if (!$Live) {
        $native = Start-Process -FilePath $FilePath -ArgumentList $ArgumentLine -NoNewWindow -Wait -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr -ErrorAction Stop
        return [int]$native.ExitCode
    }
    # Start-Process without -Wait returned a wrong exit code in Windows CI.
    # Own the process and drain both pipes concurrently. Log lines in their
    # original stream, and mirror each to the host without emitting objects.
    $native = New-Object System.Diagnostics.Process
    $native.StartInfo.FileName = $FilePath
    $native.StartInfo.Arguments = $ArgumentLine
    $native.StartInfo.UseShellExecute = $false
    $native.StartInfo.CreateNoWindow = $true
    $native.StartInfo.RedirectStandardOutput = $true
    $native.StartInfo.RedirectStandardError = $true
    $writers = @()
    $started = $false
    try {
        foreach ($path in @($stdout,$stderr)) {
            $writer = [IO.StreamWriter]::new($path,$false,[Text.UTF8Encoding]::new($true))
            $writer.AutoFlush = $true
            $writers += $writer
        }
        if (!$native.Start()) { throw 'Native process did not start' }
        $started = $true
        $readers = @($native.StandardOutput,$native.StandardError)
        $reads = @($readers[0].ReadLineAsync(),$readers[1].ReadLineAsync())
        while ($null -ne $reads[0] -or $null -ne $reads[1]) {
            $progress = $false
            for ($streamIndex=0; $streamIndex -lt 2; $streamIndex++) {
                $read = $reads[$streamIndex]
                if ($null -eq $read -or !$read.IsCompleted) { continue }
                $awaiter = $read.GetAwaiter()
                $line = $awaiter.GetResult()
                $progress = $true
                if ($null -eq $line) {
                    $reads[$streamIndex] = $null
                } else {
                    $writers[$streamIndex].WriteLine($line)
                    Write-Host $line
                    $reads[$streamIndex] = $readers[$streamIndex].ReadLineAsync()
                }
            }
            if (!$progress) { Start-Sleep -Milliseconds 10 }
        }
        $native.WaitForExit()
        $exitCode = [int]$native.ExitCode
    } finally {
        foreach ($writer in $writers) { $writer.Dispose() }
        $native.Dispose()
    }
    return $exitCode
}
