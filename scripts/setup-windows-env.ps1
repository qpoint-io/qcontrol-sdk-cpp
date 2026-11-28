# Install, check, or enter the Windows toolchain for the qcontrol C++ SDK.
#
# The public C headers include <sys/types.h>. MSVC does not ship that header,
# so this SDK builds with MinGW-w64 inside MSYS2 or, if that is what is
# installed, Cygwin. The script does not install Rust, Zig, Frida, or MSVC.
#
# Usage:
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\setup-windows-env.ps1
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\setup-windows-env.ps1 -VerifyOnly
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\setup-windows-env.ps1 -Exec cmake --version
#
# -Exec is what sdk/cpp/run.cmd calls. With no command it runs make. A leading
# cmake, ctest, or another tool the environment provides runs that tool
# instead of being passed to make.

# Arguments are parsed by hand, after the helpers below are defined. A
# param() block would treat -I, -o, and --version as parameters of this
# script. $args is also wrong: PowerShell treats -Name:value as a named
# parameter, so -IC:\include is split and the drive letter is lost.
Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

# Tools that must run themselves. Anything else is a Makefile target and is
# handed to make, matching qmake's "arguments are make arguments" default
# while still letting cmake and ctest be started from PowerShell.
$DirectTools = @(
    "cmake", "ctest", "ccmake",
    "gcc", "g++", "cc", "c++",
    "clang", "clang++",
    "python", "python3", "curl", "bash", "pacman"
)

function Get-WindowsArguments {
    # CommandLineToArgvW keeps -IC:\include as one argument. PowerShell's
    # own parameter binder does not, because of the colon.
    if (-not ("QcontrolCpp.NativeCommandLine" -as [type])) {
        Add-Type -Namespace QcontrolCpp -Name NativeCommandLine -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("shell32.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode)]
public static extern System.IntPtr CommandLineToArgvW(string lpCmdLine, out int pNumArgs);
[System.Runtime.InteropServices.DllImport("kernel32.dll")]
public static extern System.IntPtr LocalFree(System.IntPtr hMem);
'@
    }
    $count = 0
    $argvPtr = [QcontrolCpp.NativeCommandLine]::CommandLineToArgvW([Environment]::CommandLine, [ref]$count)
    if ($argvPtr -eq [IntPtr]::Zero) {
        throw "Could not read the Windows command line."
    }
    try {
        $argv = New-Object string[] $count
        for ($i = 0; $i -lt $count; $i++) {
            $argPtr = [System.Runtime.InteropServices.Marshal]::ReadIntPtr($argvPtr, $i * [IntPtr]::Size)
            $argv[$i] = [System.Runtime.InteropServices.Marshal]::PtrToStringUni($argPtr)
        }
    } finally {
        [void][QcontrolCpp.NativeCommandLine]::LocalFree($argvPtr)
    }
    # argv is powershell.exe, its own switches, -File, the script path,
    # then the arguments that belong to this script.
    for ($i = 1; $i -lt $argv.Length; $i++) {
        if ($argv[$i] -eq "-File" -and ($i + 1) -lt $argv.Length) {
            $start = $i + 2
            if ($start -ge $argv.Length) {
                return @()
            }
            return @($argv[$start..($argv.Length - 1)])
        }
    }
    throw "The launcher did not invoke this script with -File."
}

function Get-MsysSystem {
    switch ([System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture) {
        "Arm64" { return "CLANGARM64" }
        "X64" { return "UCRT64" }
        default {
            throw "Unsupported Windows architecture: $([System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture)."
        }
    }
}

function Find-UnixRoot {
    $candidates = @(
        $env:QCONTROL_CPP_UNIX_ROOT,
        $env:MSYS2_ROOT,
        "C:\msys64",
        "C:\tools\msys64",
        "C:\cygwin64",
        "C:\cygwin"
    )
    foreach ($candidate in $candidates) {
        if ([string]::IsNullOrWhiteSpace($candidate)) {
            continue
        }
        $bash = Join-Path $candidate "usr\bin\bash.exe"
        if (-not (Test-Path -LiteralPath $bash)) {
            $bash = Join-Path $candidate "bin\bash.exe"
        }
        if (Test-Path -LiteralPath $bash) {
            return @{ Root = $candidate; Bash = $bash }
        }
    }
    return $null
}

function ConvertTo-UnixPath {
    param([string]$Path)
    $normalized = $Path -replace "\\", "/"
    if ($normalized -match "^([A-Za-z]):/(.*)$") {
        $drive = $matches[1].ToLowerInvariant()
        return "/$drive/$($matches[2])"
    }
    return $normalized
}

function Quote-Bash {
    param([string]$Value)
    $escaped = $Value.Replace("'", "'\''")
    return "'$escaped'"
}

function Get-PackageNames {
    param([string]$System)
    # UCRT64 is the x64 default. CLANGARM64 is the aarch64 MSYS2 environment.
    # Cygwin uses the unsuffixed package names.
    switch ($System) {
        "UCRT64" {
            return @(
                "mingw-w64-ucrt-x86_64-gcc",
                "mingw-w64-ucrt-x86_64-cmake",
                "make", "python", "curl"
            )
        }
        "CLANGARM64" {
            return @(
                "mingw-w64-clang-aarch64-clang",
                "mingw-w64-clang-aarch64-cmake",
                "make", "python", "curl"
            )
        }
        default { return @("gcc-g++", "cmake", "make", "python3", "curl") }
    }
}

function Invoke-Unix {
    param(
        [hashtable]$Unix,
        [string]$System,
        [string]$BashCommand
    )
    $previousMsystem = $env:MSYSTEM
    $previousChere = $env:CHERE_INVOKING
    try {
        # MSYSTEM selects the MinGW toolchain namespace. CHERE_INVOKING keeps
        # bash from changing to the installing user's home directory.
        if ($System) {
            $env:MSYSTEM = $System
        }
        $env:CHERE_INVOKING = "enabled_from_qcontrol_cpp"
        # The script file is CRLF. Bash treats the CR as part of the command
        # and then fails a probe that succeeded when typed by hand.
        $unixCommand = $BashCommand -replace "`r", ""
        & $Unix.Bash -lc $unixCommand
        # finally runs before the function returns. Capture the native exit
        # code first so restoring the environment cannot replace it.
        $script:qcontrolCppUnixExit = $LASTEXITCODE
    } finally {
        if ($null -eq $previousMsystem) {
            Remove-Item Env:\MSYSTEM -ErrorAction SilentlyContinue
        } else {
            $env:MSYSTEM = $previousMsystem
        }
        if ($null -eq $previousChere) {
            Remove-Item Env:\CHERE_INVOKING -ErrorAction SilentlyContinue
        } else {
            $env:CHERE_INVOKING = $previousChere
        }
    }
}

function Test-Toolchain {
    param([hashtable]$Unix, [string]$System)
    # One translation unit is enough to prove <sys/types.h> and a C++20
    # compiler are both visible to the same toolchain. The here-string stays
    # literal so PowerShell does not eat the Bash parameter expansion.
    # ${CXX:-g++} is mishandled when this string crosses PowerShell into
    # MSYS bash, so the probe names the compilers the setup installs.
    $check = @'
cxx=$(command -v g++ || command -v clang++) && cc=$(command -v gcc || command -v clang) && command -v cmake && command -v make && command -v python3 && command -v curl && echo "#include <sys/types.h>" | "$cxx" -std=c++20 -x c++ -c -o /dev/null -
'@
    # Bash prints compiler paths. Discard that stream so a successful
    # probe's "0" exit code is what the caller tests, not the path text.
    Invoke-Unix -Unix $Unix -System $System -BashCommand $check | Out-Null
    return $script:qcontrolCppUnixExit -eq 0
}

$VerifyOnly = $false
$Exec = $false
$Command = @()
foreach ($arg in (Get-WindowsArguments)) {
    if (-not $Exec -and $arg -eq "-VerifyOnly") {
        $VerifyOnly = $true
        continue
    }
    if (-not $Exec -and $arg -eq "-Exec") {
        $Exec = $true
        continue
    }
    if ($Exec) {
        $Command += $arg
    } else {
        throw "Unknown argument: $arg"
    }
}

$system = Get-MsysSystem
$unix = Find-UnixRoot
if ($null -eq $unix) {
    if ($VerifyOnly -or $Exec) {
        [Console]::Error.WriteLine("MSYS2 or Cygwin is not installed. Run this script without -VerifyOnly to install MSYS2.")
        exit 1
    }
    $winget = Get-Command winget -ErrorAction SilentlyContinue
    if ($null -eq $winget) {
        throw "winget is required to install MSYS2, and neither MSYS2 nor Cygwin was found."
    }
    & winget install --id MSYS2.MSYS2 -e --accept-package-agreements --accept-source-agreements
    $unix = Find-UnixRoot
    if ($null -eq $unix) {
        throw "MSYS2 installed but bash.exe was not found under C:\msys64."
    }
}

$isCygwin = $unix.Bash -like "*\cygwin*\bin\bash.exe"
$msystem = if ($isCygwin) { $null } else { $system }
$packages = Get-PackageNames -System $(if ($isCygwin) { "CYGWIN" } else { $system })

if ($Exec) {
    $cwd = (Get-Location).Path
    $unixCwd = ConvertTo-UnixPath $cwd
    $words = @()
    if ($Command) { $words = @($Command) }
    # A leading -- is discarded. Callers can use it to separate this
    # script's switch from a tool argument that starts with a dash.
    if ($words.Count -gt 0 -and $words[0] -eq "--") {
        if ($words.Count -gt 1) { $words = $words[1..($words.Count - 1)] } else { $words = @() }
    }
    if ($words.Count -eq 0) {
        $program = "make"
        $toolArgs = @()
    } elseif ($DirectTools -contains $words[0]) {
        $program = $words[0]
        if ($words.Count -gt 1) { $toolArgs = $words[1..($words.Count - 1)] } else { $toolArgs = @() }
    } else {
        $program = "make"
        $toolArgs = $words
    }
    # g++ and cmake run inside MSYS, where a backslash is an escape and a
    # drive-letter path is not a normal filename. Rewrite those arguments
    # into /c/Users/... form before Bash sees them.
    $unixArgs = foreach ($arg in $toolArgs) {
        if ($arg -match "^(-I)([A-Za-z]:\\.*)$") {
            $matches[1] + (ConvertTo-UnixPath $matches[2])
        } elseif ($arg -match "^[A-Za-z]:\\") {
            ConvertTo-UnixPath $arg
        } else {
            $arg
        }
    }
    $quoted = @($program) + @($unixArgs | ForEach-Object { Quote-Bash $_ })
    $joined = $quoted -join " "
    $commandLine = "cd $(Quote-Bash $unixCwd) && $joined"
    Invoke-Unix -Unix $unix -System $msystem -BashCommand $commandLine
    exit $script:qcontrolCppUnixExit
}

if (-not (Test-Toolchain -Unix $unix -System $msystem)) {
    if ($VerifyOnly) {
        [Console]::Error.WriteLine("Windows C++ SDK toolchain is incomplete.")
        exit 1
    }
    $pkgList = ($packages | ForEach-Object { Quote-Bash $_ }) -join " "
    $install = "pacman -S --needed --noconfirm $pkgList"
    Invoke-Unix -Unix $unix -System $msystem -BashCommand $install
    if ($script:qcontrolCppUnixExit -ne 0) {
        throw "pacman failed to install the C++ SDK toolchain."
    }
    if (-not (Test-Toolchain -Unix $unix -System $msystem)) {
        throw "The C++ SDK toolchain is still incomplete after install."
    }
}

Write-Output "Windows C++ SDK toolchain is present"
exit 0
