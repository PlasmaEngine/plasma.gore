<#
.SYNOPSIS
    Builds this package and packs it into a .plpkg the editor can install.

.DESCRIPTION
    A .plpkg is a zip of exactly what an installed package looks like on disk - the manifest, the
    plugin bundle, the branding, the content and the built binaries, all at the root. The editor
    extracts it straight into <project>/Plugins/<id>/<version>, so the layout here is not a
    packaging convention that something later translates: it IS the installed layout.

    The file is named <id>-<version>-<abitag>.plpkg because the editor picks a release asset by
    looking for its own ABI tag in the name. A package built against a different engine would
    install cleanly and then fail to load, so it must never be offered. A package that declares no
    plugins has no binary interface and is named <id>-<version>-any.plpkg instead.

.PARAMETER Configuration
    Development (the default), Release, Debug or Shipping. Release is the optimized Development
    ABI and is staged under the Development binary directory so dev editors load it normally.

.PARAMETER PackageDir
    Package root to build and pack. Defaults to the parent of this script's directory, allowing the
    canonical SDK copy of this script to pack a package that does not carry its own Tools directory.

.PARAMETER SkipBuild
    Pack whatever is already in Bin/ instead of compiling first.

.PARAMETER OutputDir
    Where the .plpkg is written. Defaults to the package root.
#>
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Development', 'Release', 'Shipping')]
    [string] $Configuration = 'Development',

    [string] $PackageDir,

    [switch] $SkipBuild,

    [string] $OutputDir
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# Exit codes are checked by hand below so a failed compile reports which target failed. Newer
# PowerShell would otherwise turn the non-zero exit into a terminating error first.
$PSNativeCommandUseErrorActionPreference = $false

if ([string]::IsNullOrWhiteSpace($PackageDir)) {
    $packageDir = Split-Path -Parent $PSScriptRoot
}
else {
    $packageDir = [System.IO.Path]::GetFullPath($PackageDir)
}
if ([string]::IsNullOrWhiteSpace($OutputDir)) {
    $OutputDir = $packageDir
}

$manifestPath = Join-Path $packageDir 'Package.plPackage'
if (-not (Test-Path -LiteralPath $manifestPath)) {
    throw "'$packageDir' is not a package: no Package.plPackage."
}

$manifest = Get-Content -LiteralPath $manifestPath -Raw

function Get-ManifestValue {
    param([string] $Field, [switch] $Required)

    $match = [regex]::Match($manifest, "%$Field\{`"([^`"]*)`"\}")
    if (-not $match.Success -or [string]::IsNullOrWhiteSpace($match.Groups[1].Value)) {
        if ($Required) {
            throw "Package.plPackage declares no %$Field, which the packaging step needs."
        }

        return $null
    }

    return $match.Groups[1].Value
}

$id = Get-ManifestValue 'Id' -Required
$version = Get-ManifestValue 'Version' -Required

# A package that declares no plugins has no binary interface: the same files install in every build of
# the engine, so it is packed once, named -any, and nothing is built. The editor's Pack .plpkg makes
# the same decision.
$hasNativeCode = $manifest -match '%(Runtime|Editor|EditorEngine)Plugins\{"'

if ($hasNativeCode) {
    $abiTag = Get-ManifestValue 'AbiTag' -Required

    # The manifest's tag was stamped for one configuration. Packing another one under it would produce
    # an asset the editor happily downloads and then cannot load, so the disagreement is named here
    # rather than discovered as a DLL that will not bind.
    $expectedSuffix = switch ($Configuration) {
        'Debug' { 'debug' }
        'Development' { 'dev' }
        'Release' { 'dev' }
        'Shipping' { 'rel' }
    }

    if (-not $abiTag.EndsWith("-$expectedSuffix")) {
        throw "Package.plPackage declares %AbiTag{`"$abiTag`"}, which is not a $Configuration build. Either build Development, or update the manifest's ABI tag to match the configuration you want to ship."
    }
}
else {
    $abiTag = 'any'
    $SkipBuild = $true
}

Write-Host "Packaging $id $version ($abiTag)"

# ---- build -----------------------------------------------------------------
if (-not $SkipBuild) {
    if (-not $env:PLASMA_SDK_ROOT) {
        & (Join-Path $PSScriptRoot 'Get-PlasmaSdk.ps1') -PackageDir $packageDir | Out-Null
    }

    # Read from the workspace rather than inferred: building only the last target happens to work
    # when every other one is a dependency of it, which is not something to rely on.
    $workspace = Get-ChildItem -LiteralPath $packageDir -Filter '*.workspace.cs' | Select-Object -First 1
    if ($null -eq $workspace) {
        throw "'$packageDir' has no *.workspace.cs, so there is nothing to build. Pass -SkipBuild for a package that ships only content."
    }

    $targets = @([regex]::Matches((Get-Content -LiteralPath $workspace.FullName -Raw), 'TargetNames\.Add\("([^"]+)"\)') |
        ForEach-Object { $_.Groups[1].Value })

    if ($targets.Count -eq 0) {
        throw "'$($workspace.Name)' declares no targets."
    }

    foreach ($target in $targets) {
        Write-Host "plasmabuild build $target -c $Configuration"
        Push-Location $packageDir
        try {
            & plasmabuild build $target -c $Configuration
        }
        finally {
            Pop-Location
        }

        if ($LASTEXITCODE -ne 0) {
            throw "Building '$target' failed."
        }
    }
}

# ---- stage -----------------------------------------------------------------
$sourceBinDirName = "Windows_x64_$Configuration"
$packageBinDirName = if ($Configuration -eq 'Release') { 'Windows_x64_Development' } else { $sourceBinDirName }
$binDir = Join-Path $packageDir "Bin/$sourceBinDirName"

# Android exports link against Development or Shipping engine libraries, so both builds of the runtime plugins ship.
# They are not built here: that needs the NDK and an SDK with Android engine libraries (see the Readme).
$androidConfigurations = @('Development', 'Shipping')

# A declared Android runtime needs both builds, each stamped (AbiTag.txt) with the engine build it links against. That
# engine's version and ABI epoch have to be the manifest's, or the release ships old Android libraries under a new tag.
if ($hasNativeCode -and $manifest -match 'runtime-android-arm64') {
    $abiRelease = [regex]::Match($abiTag, '\d+\.\d+\.\d+-abi\d+').Value

    foreach ($androidConfiguration in $androidConfigurations) {
        $androidBinDir = Join-Path $packageDir "Bin/Android_arm64_$androidConfiguration"
        if (-not (Test-Path -LiteralPath $androidBinDir)) {
            throw "Package.plPackage declares runtime-android-arm64 but has no Bin/Android_arm64_$androidConfiguration. Build it with plasmabuild build <runtime target> -p Android -a ARM64 -c $androidConfiguration."
        }

        $stampPath = Join-Path $androidBinDir 'AbiTag.txt'
        $stamp = if (Test-Path -LiteralPath $stampPath) { (Get-Content -LiteralPath $stampPath -Raw).Trim() } else { '' }
        if ([string]::IsNullOrEmpty($stamp)) {
            throw "Bin/Android_arm64_$androidConfiguration has no AbiTag.txt, so nothing says which engine its libraries link against. Copy Binaries/Android_$androidConfiguration/AbiTag.txt of the SDK it was built against beside them."
        }

        if (-not $stamp.Contains("-$abiRelease-")) {
            throw "Bin/Android_arm64_$androidConfiguration was built for engine '$stamp', but Package.plPackage declares %AbiTag{`"$abiTag`"}. Build it for Android again against that engine."
        }
    }
}

if (-not (Test-Path -LiteralPath $binDir)) {
    # A content-only package legitimately has no binaries; anything that declares a plugin does.
    if ($manifest -match '%(Runtime|Editor|EditorEngine)Plugins\{"') {
        throw "'$binDir' does not exist. The package declares plugins, so it has to be built before it can be packed."
    }

    Write-Host 'No binaries, packing content only.'
}

$staging = Join-Path ([System.IO.Path]::GetTempPath()) "plpkg-$id-$([System.Guid]::NewGuid().ToString('N'))"
New-Item -ItemType Directory -Path $staging | Out-Null

try {
    Copy-Item -LiteralPath $manifestPath -Destination (Join-Path $staging 'Package.plPackage')

    # Plugin discovery reads the bundle, not the manifest. A package without one installs, verifies
    # and then never loads a thing.
    $bundles = @(Get-ChildItem -LiteralPath $packageDir -Filter '*.plPluginBundle' -File)
    foreach ($bundle in $bundles) {
        Copy-Item -LiteralPath $bundle.FullName -Destination (Join-Path $staging $bundle.Name)
    }

    if ($bundles.Count -eq 0 -and $manifest -match '%(Runtime|Editor|EditorEngine)Plugins\{"') {
        throw "The package declares plugins but has no *.plPluginBundle at its root, so nothing would load it."
    }

    # Data: the conventional folders and every declared mount, which is resolved against the installed
    # directory - a mount left out installs a package that loads and is missing its data. The same list
    # as the editor's installer (plLocalPackage::CollectInstallFiles).
    $dataDirs = [System.Collections.Generic.List[string]]::new()
    foreach ($dir in @('Branding', 'Assets', 'Localization', 'EditorIcons', 'EditorScripts')) {
        $dataDirs.Add($dir)
    }

    foreach ($mount in [regex]::Matches($manifest, 'Mount\s*\{[^}]*%Path\{"([^"]+)"\}')) {
        $mountPath = $mount.Groups[1].Value.Replace('\', '/').Trim('/')
        if ($mountPath -match '(^|/)\.\.(/|$)' -or $mountPath.Contains(':')) {
            throw "Package.plPackage declares the mount '$mountPath', which is outside the package."
        }

        if (-not $dataDirs.Contains($mountPath)) {
            $dataDirs.Add($mountPath)
        }
    }

    foreach ($dir in $dataDirs) {
        $source = Join-Path $packageDir $dir
        if (Test-Path -LiteralPath $source) {
            $destination = Join-Path $staging $dir
            New-Item -ItemType Directory -Path (Split-Path -Parent $destination) -Force | Out-Null
            Copy-Item -LiteralPath $source -Destination $destination -Recurse
        }
    }

    # Public headers, so a C++ project can compile against this package rather than only load it.
    # The staged tree mirrors Source/, which is what the package's own modules put on the include
    # path, so a consumer writes the same #include <PluginDirectory/Header.h> the package's own code
    # does. A package that keeps a prepared Include/ is taken as it stands.
    # Source is read directly where there is any, rather than an Include/ beside it that may predate
    # it: that directory is derived, and a stale one ships headers that no longer describe the binary
    # next to them. Only a package with no source of its own ships Include/ as it stands.
    $includeTarget = Join-Path $staging 'Include'
    $sourceDir = Join-Path $packageDir 'Source'
    $preparedInclude = Join-Path $packageDir 'Include'

    if (Test-Path -LiteralPath $sourceDir) {
        $sourcePrefix = (Resolve-Path -LiteralPath $sourceDir).Path.TrimEnd('\', '/') + [System.IO.Path]::DirectorySeparatorChar

        $headers = @(Get-ChildItem -LiteralPath $sourceDir -Recurse -File |
            Where-Object { $_.Extension -in '.h', '.hpp', '.hxx', '.inl' })

        foreach ($header in $headers) {
            $destination = Join-Path $includeTarget $header.FullName.Substring($sourcePrefix.Length)
            New-Item -ItemType Directory -Path (Split-Path -Parent $destination) -Force | Out-Null
            Copy-Item -LiteralPath $header.FullName -Destination $destination
        }

        if ($headers.Count -gt 0) {
            Write-Host "Staged $($headers.Count) header(s) from Source/."
        }
    }
    elseif (Test-Path -LiteralPath $preparedInclude) {
        Copy-Item -LiteralPath $preparedInclude -Destination $includeTarget -Recurse
    }

    foreach ($file in @('Readme.md', 'LICENSE', 'LICENSE.txt', 'LICENSE.md', 'Package.sha256')) {
        $source = Join-Path $packageDir $file
        if (Test-Path -LiteralPath $source) {
            Copy-Item -LiteralPath $source -Destination (Join-Path $staging $file)
        }
    }

    if ($hasNativeCode -and (Test-Path -LiteralPath $binDir)) {
        $binTarget = Join-Path $staging "Bin/$packageBinDirName"
        New-Item -ItemType Directory -Path $binTarget -Force | Out-Null
        Copy-Item -Path (Join-Path $binDir '*') -Destination $binTarget -Recurse

        # Symbols are large and are not part of what a package delivers. Anyone debugging a package
        # has its source and can rebuild it. The linker's own working files go too - but NOT the
        # import libraries, which are what a C++ project links this package's plugins through.
        Get-ChildItem -LiteralPath $binTarget -File -Recurse |
            Where-Object { $_.Extension -in '.pdb', '.ilk', '.rsp' } |
            Remove-Item -Force
    }

    foreach ($androidConfiguration in $androidConfigurations) {
        $androidBinDir = Join-Path $packageDir "Bin/Android_arm64_$androidConfiguration"
        if (-not $hasNativeCode -or -not (Test-Path -LiteralPath $androidBinDir)) {
            continue
        }

        $androidTarget = Join-Path $staging "Bin/Android_arm64_$androidConfiguration"
        New-Item -ItemType Directory -Path $androidTarget -Force | Out-Null
        Copy-Item -Path (Join-Path $androidBinDir '*.so') -Destination $androidTarget

        $stampPath = Join-Path $androidBinDir 'AbiTag.txt'
        if (Test-Path -LiteralPath $stampPath) {
            Copy-Item -LiteralPath $stampPath -Destination $androidTarget
        }

        Write-Host "Staged the Android build from Bin/Android_arm64_$androidConfiguration."
    }

    # ---- pack ---------------------------------------------------------------
    if (-not (Test-Path -LiteralPath $OutputDir)) {
        New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null
    }

    $packagePath = Join-Path $OutputDir "$id-$version-$abiTag.plpkg"
    if (Test-Path -LiteralPath $packagePath) {
        Remove-Item -LiteralPath $packagePath -Force
    }

    # Written entry by entry rather than with Compress-Archive, which refuses any extension but
    # .zip, and rather than ZipFile::CreateFromDirectory, which on Windows PowerShell writes entry
    # names with backslashes. The engine normalises those, but the zip format says forward slash and
    # every other tool that opens this file expects one.
    Add-Type -AssemblyName System.IO.Compression | Out-Null
    Add-Type -AssemblyName System.IO.Compression.FileSystem | Out-Null

    $archive = [System.IO.Compression.ZipFile]::Open($packagePath, [System.IO.Compression.ZipArchiveMode]::Create)
    try {
        $prefix = (Resolve-Path -LiteralPath $staging).Path.TrimEnd('\', '/') + [System.IO.Path]::DirectorySeparatorChar

        foreach ($file in Get-ChildItem -LiteralPath $staging -Recurse -File) {
            $entry = $file.FullName.Substring($prefix.Length).Replace('\', '/')
            [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $archive, $file.FullName, $entry, [System.IO.Compression.CompressionLevel]::Optimal) | Out-Null
        }
    }
    finally {
        $archive.Dispose()
    }

    # A sidecar hash, because an import from a repository has none of the registry's guarantees -
    # there is no index to check a blob against, so this is the only thing to compare.
    $hash = (Get-FileHash -LiteralPath $packagePath -Algorithm SHA256).Hash.ToLowerInvariant()
    Set-Content -Path "$packagePath.sha256" -Value "$hash  $(Split-Path -Leaf $packagePath)" -Encoding ascii

    $size = (Get-Item -LiteralPath $packagePath).Length
    Write-Host "Wrote $packagePath ($([math]::Round($size / 1MB, 2)) MB)"
    Write-Host "sha256 $hash"

    if ($env:GITHUB_OUTPUT) {
        Add-Content -Path $env:GITHUB_OUTPUT -Value "package-path=$packagePath"
        Add-Content -Path $env:GITHUB_OUTPUT -Value "package-name=$(Split-Path -Leaf $packagePath)"
        Add-Content -Path $env:GITHUB_OUTPUT -Value "package-id=$id"
        Add-Content -Path $env:GITHUB_OUTPUT -Value "package-version=$version"
        Add-Content -Path $env:GITHUB_OUTPUT -Value "abi-tag=$abiTag"
        Add-Content -Path $env:GITHUB_OUTPUT -Value "sha256=$hash"
    }

    Write-Output $packagePath
}
finally {
    Remove-Item -LiteralPath $staging -Recurse -Force -ErrorAction SilentlyContinue
}
