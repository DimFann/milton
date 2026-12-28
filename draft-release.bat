@echo off
setlocal
pushd "%~dp0"
if errorlevel 1 exit /b 1

where gh >nul 2>nul
if errorlevel 1 (
    echo ERROR: GitHub CLI is required. Install gh and run gh auth login.
    goto failed
)

set "repo=DimFann/milton"
set "tag=latest"
set "revision="
for /f %%V in ('git rev-parse --verify HEAD') do set "revision=%%V"
if not defined revision goto failed
git diff --quiet HEAD --
if errorlevel 1 (
    echo ERROR: Commit the pending changes before building a release.
    goto failed
)

rem GitHub ignores --target for an existing tag. Never move a published tag here.
git ls-remote --exit-code --refs "https://github.com/%repo%.git" "refs/tags/%tag%" >nul
if not "%errorlevel%"=="2" (
    echo ERROR: The %tag% tag already exists or the remote check failed. Check the release and tag on GitHub.
    goto failed
)
call gh release view "%tag%" --repo "%repo%" >nul 2>&1
if not errorlevel 1 (
    echo ERROR: A %tag% release already exists. Review the existing draft on GitHub.
    goto failed
)

call build.bat
if errorlevel 1 goto failed

for %%F in ("build\milton.exe" "build\Carlito.ttf" "build\Carlito.LICENSE" "build\imgui.LICENSE" "build\SDL3.LICENSE" "LICENSE.txt" "THIRD_PARTY_NOTICES.txt" "CREDITS.md" "build\milton_icon.ico") do (
    if not exist "%%~F" (
        echo ERROR: Required package file %%~F does not exist. Build Milton first.
        goto failed
    )
)

set "archive=build\milton-%tag%.zip"
powershell.exe -NoProfile -Command "$ErrorActionPreference = 'Stop'; Compress-Archive -LiteralPath 'build\milton.exe', 'build\Carlito.ttf', 'build\Carlito.LICENSE', 'build\imgui.LICENSE', 'build\SDL3.LICENSE', 'LICENSE.txt', 'THIRD_PARTY_NOTICES.txt', 'CREDITS.md', 'build\milton_icon.ico' -DestinationPath $env:archive -Force"
if errorlevel 1 (
    echo ERROR: Could not create the release ZIP.
    goto failed
)

call gh release create "%tag%" "%archive%" --repo "%repo%" --draft --target "%revision%" --title "Milton" --notes "Source and build instructions: https://github.com/%repo%/tree/%revision%"
if errorlevel 1 (
    echo ERROR: Draft release creation or asset upload failed. Check GitHub for a partial draft before retrying.
    goto failed
)

popd
exit /b 0

:failed
popd
exit /b 1
