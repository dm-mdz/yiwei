<#
Copyright 2026 Yiwei Contributors
SPDX-License-Identifier: Apache-2.0

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.

-------------------------------------------------------------------------------
Yiwei Windows uiAccess="true" Authenticode Signing Helper
-------------------------------------------------------------------------------

Purpose:
  Windows 11 enforces two mandatory requirements for executables declaring
  uiAccess="true" in their embedded manifest (required so the floating orb and
  IME UI can stay above Start Menu / Search / UWP Shell overlays):
    1. The binary must be installed under a secure location such as
       "C:\Program Files\Yiwei\".
    2. The binary must carry a valid Authenticode digital signature whose
       certificate chains to a trusted root in LocalMachine\Root and
       LocalMachine\TrustedPublisher.

Supported Modes:
  -Mode Dev (default):
    Finds or creates a local RSA-2048 SHA-256 self-signed code-signing
    certificate in Cert:\CurrentUser\My ("CN=Yiwei Local Dev Code Signing",
    NonExportable private key - no private key file is written to disk),
    signs TargetExe with Windows SDK signtool.exe (/fd SHA256), and
    optionally exports the public .cer via -ExportCerPath so an elevated
    installer can idempotently import it into
    Cert:\LocalMachine\Root and Cert:\LocalMachine\TrustedPublisher.

  -Mode Thumbprint:
    Signs TargetExe with an existing certificate in CurrentUser\My or
    LocalMachine\My identified by -CertThumbprint (useful for CI runners,
    hardware tokens, Azure Trusted Signing, or enterprise CA certs).

  -Mode Pfx:
    Signs TargetExe with a PKCS#12 file specified by -PfxPath. Pass the
    password via -PfxPassword (SecureString) or env:YW_SIGN_PFX_PASSWORD;
    passwords are never printed or logged.

SignPath Foundation (Free Open-Source Code Signing) CI Integration:
  For official Apache-2.0 public releases, build yiwei_tray.exe with:
    cmake -S . -B build_release -DYW_WIN_UIACCESS=ON
    cmake --build build_release --config Release --target yiwei_tray
  Then either:
    A) Submit the unsigned yiwei_tray.exe artifact directly to SignPath
       Foundation via GitHub Actions (signpath/github-action-submit-signing-request)
       using your OSS signing policy (no local private key touches CI).
    B) On a self-hosted signing runner backed by a certificate store or PFX,
       invoke this script with:
         .\packaging\win\sign_win_uiaccess.ps1 `
           -Mode Thumbprint `
           -TargetExe .\build_release\shell\win\Release\yiwei_tray.exe `
           -CertThumbprint <SIGNING_CERT_SHA1> `
           -TimestampUrl http://timestamp.digicert.com
       or with -Mode Pfx -PfxPath <PATH_TO_PFX> -TimestampUrl <RFC3161_URL>.
#>

[CmdletBinding()]
param(
  [ValidateSet("Dev", "Thumbprint", "Pfx")]
  [string]$Mode = "Dev",

  [Parameter(Mandatory = $true)]
  [string]$TargetExe,

  [string]$ExportCerPath = "",

  [string]$CertSubject = "CN=Yiwei Local Dev Code Signing",

  [string]$CertFriendlyName = "Yiwei Local Dev Code Signing",

  [string]$CertThumbprint = "",

  [string]$PfxPath = "",

  [SecureString]$PfxPassword = $null,

  [string]$TimestampUrl = "",

  [string]$Description = "Yiwei Input Method and Voice Tray",

  [string]$SignToolPath = "",

  [switch]$SkipVerify
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

function Resolve-SignTool {
  param([string]$ExplicitPath)

  if ($ExplicitPath) {
    if (-not (Test-Path -LiteralPath $ExplicitPath)) {
      throw "Specified SignToolPath not found: $ExplicitPath"
    }
    return (Resolve-Path -LiteralPath $ExplicitPath).Path
  }

  $cmd = Get-Command signtool.exe -ErrorAction SilentlyContinue
  if ($cmd -and $cmd.Source) {
    return $cmd.Source
  }

  $roots = @(
    "${env:ProgramFiles(x86)}\Windows Kits\10\bin",
    "${env:ProgramFiles}\Windows Kits\10\bin"
  )
  if ($env:WindowsSdkDir) {
    $roots = @((Join-Path $env:WindowsSdkDir "bin")) + $roots
  }

  foreach ($arch in @("x64", "arm64", "x86")) {
    $archCandidates = @()
    foreach ($root in $roots) {
      if (-not (Test-Path -LiteralPath $root)) { continue }
      $found = Get-ChildItem -Path $root -Filter "signtool.exe" -Recurse -ErrorAction SilentlyContinue |
        Where-Object { $_.DirectoryName -match ([regex]::Escape("\$arch") + "$") }
      if ($found) {
        $archCandidates += $found
      }
    }
    if ($archCandidates.Count -gt 0) {
      $best = $archCandidates | Sort-Object FullName -Descending | Select-Object -First 1
      return $best.FullName
    }
  }

  throw "Windows SDK signtool.exe not found. Install Windows 10/11 SDK or pass -SignToolPath."
}

function Test-CodeSigningEku {
  param([System.Security.Cryptography.X509Certificates.X509Certificate2]$Cert)
  foreach ($ext in $Cert.Extensions) {
    if ($ext.Oid -and $ext.Oid.Value -eq "2.5.29.37") {
      $ekuExt = [System.Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension]$ext
      foreach ($oid in $ekuExt.EnhancedKeyUsages) {
        if ($oid.Value -eq "1.3.6.1.5.5.7.3.3") {
          return $true
        }
      }
    }
  }
  return $false
}

function Get-OrCreateDevCert {
  param(
    [string]$Subject,
    [string]$FriendlyName
  )

  $now = Get-Date
  $existing = Get-ChildItem -Path "Cert:\CurrentUser\My" -ErrorAction SilentlyContinue |
    Where-Object {
      $_.HasPrivateKey -and
      $_.NotAfter -gt $now.AddDays(7) -and
      ($_.Subject -eq $Subject -or $_.FriendlyName -eq $FriendlyName) -and
      (Test-CodeSigningEku -Cert $_)
    } |
    Sort-Object NotAfter -Descending |
    Select-Object -First 1

  if ($existing) {
    return [pscustomobject]@{
      Cert   = $existing
      Action = "REUSED"
    }
  }

  $created = New-SelfSignedCertificate `
    -Type CodeSigningCert `
    -Subject $Subject `
    -FriendlyName $FriendlyName `
    -CertStoreLocation "Cert:\CurrentUser\My" `
    -KeyAlgorithm RSA `
    -KeyLength 2048 `
    -HashAlgorithm SHA256 `
    -KeyExportPolicy NonExportable `
    -NotAfter $now.AddYears(5)

  return [pscustomobject]@{
    Cert   = $created
    Action = "CREATED"
  }
}

function Export-PublicCer {
  param(
    [System.Security.Cryptography.X509Certificates.X509Certificate2]$Cert,
    [string]$Path
  )
  if (-not $Path) { return }
  $parent = Split-Path -Path $Path -Parent
  if ($parent -and -not (Test-Path -LiteralPath $parent)) {
    New-Item -ItemType Directory -Path $parent -Force | Out-Null
  }
  Export-Certificate -Cert $Cert -FilePath $Path -Type CERT -Force | Out-Null
  $cerHash = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
  Write-Output "CER_EXPORTED Path=$Path Thumbprint=$($Cert.Thumbprint) SHA256=$cerHash"
}

if (-not (Test-Path -LiteralPath $TargetExe)) {
  throw "Target executable not found: $TargetExe"
}
$resolvedExe = (Resolve-Path -LiteralPath $TargetExe).Path

# Convenience inference when caller supplies -CertThumbprint or -PfxPath directly
if (-not $PSBoundParameters.ContainsKey("Mode")) {
  if ($CertThumbprint) {
    $Mode = "Thumbprint"
  } elseif ($PfxPath) {
    $Mode = "Pfx"
  }
}

$signTool = Resolve-SignTool -ExplicitPath $SignToolPath
Write-Output "SIGNTOOL=$signTool"
Write-Output "MODE=$Mode"
Write-Output "TARGET=$resolvedExe"

$signArgs = @("sign", "/fd", "SHA256", "/d", $Description)
$usedCert = $null
$bstrPtr = [IntPtr]::Zero
$plainPwd = $null

try {
  switch ($Mode) {
    "Dev" {
      $devRes = Get-OrCreateDevCert -Subject $CertSubject -FriendlyName $CertFriendlyName
      $usedCert = $devRes.Cert
      Write-Output "DEV_CERT_$($devRes.Action) Subject=$($usedCert.Subject) Thumbprint=$($usedCert.Thumbprint) NotAfter=$($usedCert.NotAfter.ToString('yyyy-MM-dd'))"
      $signArgs += @("/s", "My", "/sha1", $usedCert.Thumbprint)
    }

    "Thumbprint" {
      $cleanThumb = ($CertThumbprint -replace "\s+", "").ToUpperInvariant()
      if (-not $cleanThumb) {
        throw "Mode Thumbprint requires -CertThumbprint."
      }
      $cuCert = Get-ChildItem -Path "Cert:\CurrentUser\My\$cleanThumb" -ErrorAction SilentlyContinue
      $lmCert = Get-ChildItem -Path "Cert:\LocalMachine\My\$cleanThumb" -ErrorAction SilentlyContinue
      if ($cuCert) {
        $usedCert = $cuCert
        $signArgs += @("/s", "My", "/sha1", $cleanThumb)
      } elseif ($lmCert) {
        $usedCert = $lmCert
        $signArgs += @("/sm", "/s", "My", "/sha1", $cleanThumb)
      } else {
        throw "Certificate thumbprint $cleanThumb not found in CurrentUser\My or LocalMachine\My."
      }
      Write-Output "CERT_SELECTED Subject=$($usedCert.Subject) Thumbprint=$($usedCert.Thumbprint)"
    }

    "Pfx" {
      if (-not $PfxPath -or -not (Test-Path -LiteralPath $PfxPath)) {
        throw "Mode Pfx requires an existing -PfxPath."
      }
      $resolvedPfx = (Resolve-Path -LiteralPath $PfxPath).Path
      $signArgs += @("/f", $resolvedPfx)

      if ($null -ne $PfxPassword) {
        $bstrPtr = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($PfxPassword)
        $plainPwd = [Runtime.InteropServices.Marshal]::PtrToStringAuto($bstrPtr)
      } elseif ($env:YW_SIGN_PFX_PASSWORD) {
        $plainPwd = $env:YW_SIGN_PFX_PASSWORD
      }
      if ($plainPwd) {
        $signArgs += @("/p", $plainPwd)
      }
    }
  }

  if ($TimestampUrl) {
    $signArgs += @("/tr", $TimestampUrl, "/td", "SHA256")
  }

  $signArgs += $resolvedExe

  $prevEap = $ErrorActionPreference
  try {
    $ErrorActionPreference = "Continue"
    $signOut = & $signTool @signArgs 2>&1
    $signExit = $LASTEXITCODE
  } finally {
    $ErrorActionPreference = $prevEap
  }
  foreach ($line in $signOut) {
    $text = [string]$line
    if ($plainPwd -and $text.Contains($plainPwd)) {
      $text = $text.Replace($plainPwd, "[REDACTED]")
    }
    Write-Output "SIGNTOOL_OUT: $text"
  }
  if ($signExit -ne 0) {
    throw "signtool.exe sign failed with exit code $signExit."
  }
} finally {
  $plainPwd = $null
  if ($bstrPtr -ne [IntPtr]::Zero) {
    [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($bstrPtr)
    $bstrPtr = [IntPtr]::Zero
  }
}

if ($ExportCerPath -and $usedCert) {
  Export-PublicCer -Cert $usedCert -Path $ExportCerPath
}

$exeHash = (Get-FileHash -LiteralPath $resolvedExe -Algorithm SHA256).Hash
Write-Output "SIGNED_SHA256=$exeHash"

if (-not $SkipVerify) {
  $sig = Get-AuthenticodeSignature -LiteralPath $resolvedExe
  $signerSubj = if ($sig.SignerCertificate) { $sig.SignerCertificate.Subject } else { "<none>" }
  $signerThumb = if ($sig.SignerCertificate) { $sig.SignerCertificate.Thumbprint } else { "<none>" }

  Write-Output "AUTHENTICODE_STATUS=$($sig.Status)"
  Write-Output "AUTHENTICODE_SIGNER=$signerSubj"
  Write-Output "AUTHENTICODE_THUMBPRINT=$signerThumb"
  Write-Output "AUTHENTICODE_MESSAGE=$($sig.StatusMessage)"

  if ($sig.Status -eq "NotSigned" -or $sig.Status -eq "HashMismatch" -or -not $sig.SignerCertificate) {
    throw "Signature verification failed: Status=$($sig.Status) Message=$($sig.StatusMessage)"
  }

  $prevEapVerify = $ErrorActionPreference
  try {
    $ErrorActionPreference = "Continue"
    $verifyOut = & $signTool verify /pa /v $resolvedExe 2>&1
    $verifyExit = $LASTEXITCODE
  } finally {
    $ErrorActionPreference = $prevEapVerify
  }
  if ($verifyExit -eq 0) {
    Write-Output "SIGNTOOL_VERIFY_PA=VALID"
  } elseif ($Mode -eq "Dev" -and $sig.Status -eq "UnknownError") {
    Write-Output "SIGNTOOL_VERIFY_PA=UNTRUSTED_ROOT_PENDING_UAC_IMPORT (expected before importing .cer into LocalMachine\Root and LocalMachine\TrustedPublisher)"
  } else {
    foreach ($vline in $verifyOut) {
      Write-Output "SIGNTOOL_VERIFY_OUT: $([string]$vline)"
    }
    throw "signtool.exe verify /pa failed with exit code $verifyExit."
  }
}

Write-Output "SIGN_COMPLETE=OK"
