param(
    [Parameter(Mandatory=$true)][string]$Repo,
    [Parameter(Mandatory=$true)][string]$Version,
    [Parameter(Mandatory=$true)][int]$VersionCode,
    [Parameter(Mandatory=$true)][string]$CiaPath,
    [Parameter(Mandatory=$true)][string]$ManifestPath
)

$ErrorActionPreference = 'Stop'
$ChannelBranch = 'update-channel'
$CiaName = 'midiplayer.cia'
$Utf8NoBom = New-Object System.Text.UTF8Encoding($false)

function Invoke-GhApi {
    param(
        [Parameter(Mandatory=$true)][string]$Endpoint,
        [string]$Method = 'GET',
        [object]$Body = $null
    )

    $ghArgs = @('api', '--method', $Method, $Endpoint)
    $tempJson = $null
    try {
        if ($null -ne $Body) {
            $tempJson = [IO.Path]::GetTempFileName()
            $json = $Body | ConvertTo-Json -Depth 12 -Compress
            [IO.File]::WriteAllText($tempJson, $json, $Utf8NoBom)
            $ghArgs += @('--input', $tempJson)
        }

        $output = & gh @ghArgs 2>&1
        if ($LASTEXITCODE -ne 0) {
            throw ($output -join "`n")
        }
        if (-not $output) { return $null }
        return (($output -join "`n") | ConvertFrom-Json)
    }
    finally {
        if ($tempJson -and (Test-Path -LiteralPath $tempJson)) {
            Remove-Item -LiteralPath $tempJson -Force
        }
    }
}

if (-not (Test-Path -LiteralPath $CiaPath -PathType Leaf)) {
    throw "CIA not found: $CiaPath"
}

Write-Host '  Reading repository information...'
$repoInfo = Invoke-GhApi -Endpoint "repos/$Repo"
$defaultBranch = [string]$repoInfo.default_branch
$defaultRef = Invoke-GhApi -Endpoint "repos/$Repo/git/ref/heads/$defaultBranch"

$channelRef = $null
try {
    $channelRef = Invoke-GhApi -Endpoint "repos/$Repo/git/ref/heads/$ChannelBranch"
}
catch {
    if ($_.Exception.Message -notmatch '404|Not Found') { throw }
}

if ($null -ne $channelRef) {
    $parentSha = [string]$channelRef.object.sha
}
else {
    $parentSha = [string]$defaultRef.object.sha
}

$ciaFile = Get-Item -LiteralPath $CiaPath
$ciaSize = [long]$ciaFile.Length
$ciaHash = (Get-FileHash -LiteralPath $CiaPath -Algorithm SHA256).Hash.ToLowerInvariant()
$ciaUrl = "https://raw.githubusercontent.com/$Repo/$ChannelBranch/$CiaName"

$manifest = [ordered]@{
    version = $Version
    version_code = $VersionCode
    cia_url = $ciaUrl
    cia_size = $ciaSize
    cia_sha256 = $ciaHash
}
$manifestJson = $manifest | ConvertTo-Json
[IO.File]::WriteAllText($ManifestPath, $manifestJson, $Utf8NoBom)

Write-Host ('  CIA size: ' + $ciaSize + ' bytes')
Write-Host ('  CIA SHA256: ' + $ciaHash)
Write-Host '  Uploading CIA blob to the update channel...'
$ciaBase64 = [Convert]::ToBase64String([IO.File]::ReadAllBytes($CiaPath))
$ciaBlob = Invoke-GhApi -Endpoint "repos/$Repo/git/blobs" -Method 'POST' -Body @{
    content = $ciaBase64
    encoding = 'base64'
}
$ciaBase64 = $null
[GC]::Collect()

$manifestBase64 = [Convert]::ToBase64String([IO.File]::ReadAllBytes($ManifestPath))
$manifestBlob = Invoke-GhApi -Endpoint "repos/$Repo/git/blobs" -Method 'POST' -Body @{
    content = $manifestBase64
    encoding = 'base64'
}

$tree = Invoke-GhApi -Endpoint "repos/$Repo/git/trees" -Method 'POST' -Body @{
    tree = @(
        @{ path = $CiaName; mode = '100644'; type = 'blob'; sha = [string]$ciaBlob.sha },
        @{ path = 'version.json'; mode = '100644'; type = 'blob'; sha = [string]$manifestBlob.sha }
    )
}

$commit = Invoke-GhApi -Endpoint "repos/$Repo/git/commits" -Method 'POST' -Body @{
    message = "Update channel v$Version"
    tree = [string]$tree.sha
    parents = @($parentSha)
}

if ($null -ne $channelRef) {
    Invoke-GhApi -Endpoint "repos/$Repo/git/refs/heads/$ChannelBranch" -Method 'PATCH' -Body @{
        sha = [string]$commit.sha
        force = $true
    } | Out-Null
}
else {
    Invoke-GhApi -Endpoint "repos/$Repo/git/refs" -Method 'POST' -Body @{
        ref = "refs/heads/$ChannelBranch"
        sha = [string]$commit.sha
    } | Out-Null
}

Write-Host '  Update channel published:'
Write-Host "  https://raw.githubusercontent.com/$Repo/$ChannelBranch/version.json"
Write-Host "  https://raw.githubusercontent.com/$Repo/$ChannelBranch/$CiaName"
