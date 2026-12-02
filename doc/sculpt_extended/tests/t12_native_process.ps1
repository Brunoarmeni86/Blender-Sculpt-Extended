# Windows PowerShell 5.1: native stderr is not a PowerShell exception.
# Keep streams separate and decide success only from the actual process exit code.
function Invoke-T12NativeProcess {
    param([string]$FilePath,[string]$ArgumentLine,[string]$LogBase)
    $stdout = $LogBase + '.log'
    $stderr = $LogBase + '.stderr.log'
    Write-Host "Running $FilePath; stdout: $stdout; stderr: $stderr"
    $process = Start-Process -FilePath $FilePath -ArgumentList $ArgumentLine -NoNewWindow -Wait -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr -ErrorAction Stop
    return [int]$process.ExitCode
}
