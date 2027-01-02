# SPDX-License-Identifier: GPL-3.0-or-later
<#
.SYNOPSIS
Build both platforms, commit and push VERSION, then create an unpublished GitHub release.
.EXAMPLE
.\draft-release.ps1 -Minor
.EXAMPLE
.\draft-release.ps1 -Major -Distribution Ubuntu
.EXAMPLE
.\draft-release.ps1 -Retry
Rebuild the current version after pushing its version commit if no draft exists.
#>
param([switch]$Major, [switch]$Minor, [switch]$Retry, [string]$Distribution)
$ErrorActionPreference = 'Stop'
if ([int]$Major.IsPresent + [int]$Minor.IsPresent + [int]$Retry.IsPresent -ne 1) {
    throw 'Choose exactly one of -Major, -Minor or -Retry.'
}

function Invoke-ReleaseCommand {
    param([string]$Tool)
    & $Tool @args
    if ($LASTEXITCODE) { throw "$Tool $args failed ($LASTEXITCODE)." }
}

Push-Location $PSScriptRoot
try {
    $repo = 'DimFann/milton'
    Invoke-ReleaseCommand gh auth status --active --hostname github.com | Out-Null
    $branch = Invoke-ReleaseCommand gh repo view $repo --json defaultBranchRef --jq .defaultBranchRef.name
    if (!$branch -or (Invoke-ReleaseCommand git branch --show-current) -ne $branch) {
        throw "Check out the default branch '$branch' before drafting."
    }
    if (Invoke-ReleaseCommand git status --porcelain) { throw 'Commit pending changes before drafting.' }
    $head = Invoke-ReleaseCommand git rev-parse HEAD
    $remote = Invoke-ReleaseCommand git ls-remote --exit-code origin "refs/heads/$branch"
    if (($remote -split '\s+')[0] -ne $head) { throw "Synchronize $branch with origin first." }

    $path = Join-Path $PSScriptRoot VERSION
    $original = [IO.File]::ReadAllText($path)
    $version = $original.Trim()
    if ($version -notmatch '^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$') { throw 'Expected MAJOR.MINOR in VERSION.' }
    $currentMajor = [int]$Matches[1]
    $currentMinor = [int]$Matches[2]
    if ($Major) { $version = "$($currentMajor + 1).0" }
    if ($Minor) { $version = "$currentMajor.$($currentMinor + 1)" }
    $tag = "df-v$version"
    if ((Invoke-ReleaseCommand git tag --list $tag) -or
        (Invoke-ReleaseCommand git ls-remote origin "refs/tags/$tag")) {
        throw "Tag $tag already exists."
    }
    # Unpublished drafts can exist without a Git tag.
    $tags = Invoke-ReleaseCommand gh api --paginate "repos/$repo/releases?per_page=100" --jq '.[].tag_name'
    if ($tags -contains $tag) { throw "Release $tag already exists. Check GitHub drafts." }

    # Build the candidate version before committing it. Restore the previous
    # contents on failure without overwriting edits made while building.
    try {
        if (!$Retry) { [IO.File]::WriteAllText($path, $version + [char]10, [Text.Encoding]::ASCII) }
        & "$PSScriptRoot\build.ps1" -Publish -Distribution $Distribution
        $base = "publish/Milton-DF-v$version"
        $assets = @("$base-win-x64.zip", "$base-linux-x64.tar.gz")
        foreach ($file in $assets) {
            if (!(Get-Item -LiteralPath $file).Length) { throw "Empty package $file" }
        }
        if ((Invoke-ReleaseCommand git rev-parse HEAD) -ne $head -or
            (Invoke-ReleaseCommand git branch --show-current) -ne $branch -or
            (Invoke-ReleaseCommand git status --porcelain -- . ':(exclude)VERSION') -or
            (Get-Content VERSION -Raw).Trim() -ne $version) {
            throw 'The checkout changed during the build.'
        }
        if (!$Retry) {
            Invoke-ReleaseCommand git commit --only -m "Release $tag" -- VERSION
        }
    } catch {
        if (!$Retry -and (Get-Content VERSION -Raw).Trim() -eq $version) {
            [IO.File]::WriteAllText($path, $original, [Text.Encoding]::ASCII)
        }
        throw
    }
    $revision = Invoke-ReleaseCommand git rev-parse HEAD
    if (!$Retry) {
        git push origin "HEAD:refs/heads/$branch"
        if ($LASTEXITCODE) { throw 'Version committed locally. Resolve the push, then run draft-release.ps1 -Retry.' }
    }
    gh release create $tag --repo $repo --draft --title "Milton (DF) v$version" --generate-notes --target $revision @assets
    if ($LASTEXITCODE) { throw 'Check GitHub for a partial draft. If none exists, run draft-release.ps1 -Retry.' }
} finally { Pop-Location }
