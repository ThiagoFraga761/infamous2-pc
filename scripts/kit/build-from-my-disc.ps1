# inFAMOUS 2 -- build the game from YOUR OWN disc dump (Windows).
#
#   build-from-my-disc.bat                      asks for the game folder
#   powershell -File build-from-my-disc.ps1 -GameDir D:\games\BCUS98125 [-Coop] [-Check]
#
# The build runs in MSYS2's UCRT64 environment (MinGW-w64, the toolkit's
# Windows path). This script finds MSYS2 (installs it with winget if you say
# yes), installs the compilers and libraries with pacman, and runs
# build-from-my-disc.sh there. PS3_GAME\USRDIR\EBOOT.elf must be the decrypted
# executable (RPCS3: Utilities > Decrypt PS3 Binaries).
param(
    [string]$GameDir = "",
    [string]$Eboot = "",
    [switch]$Coop,
    [switch]$Check,
    [switch]$Force,
    [int]$Jobs = 0
)
$ErrorActionPreference = "Stop"
$Here = Split-Path -Parent $MyInvocation.MyCommand.Path

function Fail($msg) { Write-Host "`nERRO / ERROR: $msg" -ForegroundColor Red; exit 1 }

# ---- MSYS2 ------------------------------------------------------------------
$Msys = if ($env:MSYS2_ROOT) { $env:MSYS2_ROOT } else { "C:\msys64" }
$Bash = Join-Path $Msys "usr\bin\bash.exe"
if (-not (Test-Path $Bash)) {
    Write-Host "MSYS2 is not installed ($Msys). It provides the compilers this build needs."
    $ans = Read-Host "Install it now with winget? [y/N]"
    if ($ans -notmatch '^[yYsS]') { Fail "install MSYS2 from https://www.msys2.org (to C:\msys64) and run this again" }
    winget install --id MSYS2.MSYS2 -e --accept-source-agreements --accept-package-agreements
    if (-not (Test-Path $Bash)) { Fail "MSYS2 did not land in $Msys; set MSYS2_ROOT to where it is" }
}

$env:MSYSTEM = "UCRT64"
$env:CHERE_INVOKING = "1"
$pkgs = "mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-clang mingw-w64-ucrt-x86_64-cmake " +
        "mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-python mingw-w64-ucrt-x86_64-SDL2 " +
        "mingw-w64-ucrt-x86_64-vulkan-headers mingw-w64-ucrt-x86_64-vulkan-loader " +
        "mingw-w64-ucrt-x86_64-glslang mingw-w64-ucrt-x86_64-libpng"
Write-Host "==> MSYS2 UCRT64 packages (pacman --needed: only what is missing)"
& $Bash -lc "pacman -S --needed --noconfirm $pkgs"
if ($LASTEXITCODE -ne 0) { Fail "pacman could not install the packages" }

# ---- the game folder --------------------------------------------------------
if (-not $GameDir) {
    Add-Type -AssemblyName System.Windows.Forms
    $dlg = New-Object System.Windows.Forms.FolderBrowserDialog
    $dlg.Description = "inFAMOUS 2: the folder of your disc dump (the one with PS3_GAME)"
    if ($dlg.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) { Fail "no folder chosen" }
    $GameDir = $dlg.SelectedPath
}
if (-not (Test-Path $GameDir -PathType Container)) { Fail "$GameDir is not a folder" }

# ---- the build, in UCRT64 ---------------------------------------------------
function Posix($p) { (& $Bash -lc "cygpath -u '$($p -replace "'", "'\''")'").Trim() }
$shArgs = @()
if ($Coop)  { $shArgs += "--coop" }
if ($Check) { $shArgs += "--check" }
if ($Force) { $shArgs += "--force" }
if ($Jobs -gt 0) { $shArgs += @("--jobs", "$Jobs") }
if ($Eboot) { $shArgs += @("--eboot", "'$(Posix $Eboot)'") }
$script = "$(Posix $Here)/build-from-my-disc.sh"
& $Bash -lc "'$script' $($shArgs -join ' ') '$(Posix $GameDir)'"
exit $LASTEXITCODE
