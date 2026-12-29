# Runs idf.py for this project with ESP-IDF v6.0.2 (installed by Espressif's EIM into C:\Espressif).
#   .\idf.ps1 build
#   .\idf.ps1 -p COM14 flash
# The EIM profile points the component manager at its offline copy (IDF_COMPONENT_LOCAL_STORAGE_URL), which only has
# LVGL 9.4.0; unset it so components come from the online registry at the versions pinned in main/idf_component.yml.
. C:\Espressif\tools\Microsoft.v6.0.2.PowerShell_profile.ps1 *> $null
Remove-Item env:IDF_COMPONENT_LOCAL_STORAGE_URL -ErrorAction SilentlyContinue
# from Git Bash idf.py refuses to run, and the exit code still says 0
Remove-Item env:MSYSTEM -ErrorAction SilentlyContinue
Push-Location $PSScriptRoot
try { idf.py @args; exit $LASTEXITCODE } finally { Pop-Location }
