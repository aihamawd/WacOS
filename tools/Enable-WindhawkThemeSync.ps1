#Requires -RunAsAdministrator
<#
.SYNOPSIS
    Sets Windhawk's custom-corner-radius mod to match the active WacOS theme (Tahoe by default)
    and grants the current user SetValue permission on ONLY the custom-corner-radius registry keys
    so WacOSShell.exe can keep Windows app corner radii automatically in sync on every WacOS theme switch.
#>
param(
    [string]$UserName = "$env:USERDOMAIN\$env:USERNAME"
)

$ErrorActionPreference = 'Stop'

$modKey      = 'HKLM:\SOFTWARE\Windhawk\Engine\Mods\custom-corner-radius'
$settingsKey = "$modKey\Settings"

if (-not (Test-Path $settingsKey)) {
    throw "Windhawk custom-corner-radius registry key not found: $settingsKey"
}

# 1. Grant scoped SetValue + QueryValues permission on ONLY the mod key and its Settings subkey
#    (Canonicalize existing DACL using raw SecurityIdentifiers so capability SIDs never fail translation.)
$userSid = ([System.Security.Principal.NTAccount]$UserName).Translate([System.Security.Principal.SecurityIdentifier])
foreach ($path in @($modKey, $settingsKey)) {
    $oldAcl = Get-Acl $path
    $newAcl = New-Object System.Security.AccessControl.RegistrySecurity
    $newAcl.SetAccessRuleProtection($oldAcl.AreAccessRulesProtected, $false)

    $rulesToKeep = $oldAcl.GetAccessRules($true, $oldAcl.AreAccessRulesProtected, [System.Security.Principal.SecurityIdentifier])
    foreach ($r in $rulesToKeep) {
        $copy = New-Object System.Security.AccessControl.RegistryAccessRule(
            $r.IdentityReference,
            $r.RegistryRights,
            $r.InheritanceFlags,
            $r.PropagationFlags,
            $r.AccessControlType
        )
        $newAcl.AddAccessRule($copy)
    }

    $rule = New-Object System.Security.AccessControl.RegistryAccessRule(
        $userSid,
        [System.Security.AccessControl.RegistryRights]'QueryValues,SetValue,ReadKey',
        [System.Security.AccessControl.InheritanceFlags]::None,
        [System.Security.AccessControl.PropagationFlags]::None,
        [System.Security.AccessControl.AccessControlType]::Allow
    )
    $newAcl.AddAccessRule($rule)
    Set-Acl -Path $path -AclObject $newAcl
    Write-Host "[OK] Granted SetValue to $UserName on $path" -ForegroundColor Green
}

# 2. Read current WacOS theme from ajustes.txt and apply matching corner radius immediately
$ajustes = Join-Path $env:APPDATA 'Shell\ajustes.txt'
$cfg = @{}
if (Test-Path $ajustes) {
    Get-Content $ajustes | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { $cfg[$matches[1].Trim()] = $matches[2].Trim() }
    }
}

$liquid  = ($cfg['liquid_glass'] -eq '1')
$golden  = $liquid -and ($cfg['golden_gate'] -eq '1')
$leopard = (-not $liquid) -and ($cfg['leopard'] -eq '1')

if ($liquid -and -not $golden) {
    $theme = 'Tahoe'; $radius = 26; $smallRadius = 12
} elseif ($liquid -and $golden) {
    $theme = 'Golden Gate'; $radius = 16; $smallRadius = 8
} elseif ($leopard) {
    $theme = 'Leopard'; $radius = 4; $smallRadius = 4
} else {
    $theme = 'Sequoia'; $radius = 12; $smallRadius = 6
}

Set-ItemProperty -Path $settingsKey -Name 'radius'      -Type DWord -Value $radius
Set-ItemProperty -Path $settingsKey -Name 'smallRadius' -Type DWord -Value $smallRadius

$nowUnix  = [uint32][DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
$prevTime = (Get-ItemProperty -Path $modKey -Name 'SettingsChangeTime' -ErrorAction SilentlyContinue).SettingsChangeTime
if ($null -ne $prevTime -and $nowUnix -le [uint32]$prevTime) { $nowUnix = [uint32]$prevTime + 1 }
Set-ItemProperty -Path $modKey -Name 'SettingsChangeTime' -Type DWord -Value $nowUnix

Write-Host "[OK] Applied WacOS theme '$theme' -> radius=$radius, smallRadius=$smallRadius (SettingsChangeTime=$nowUnix)" -ForegroundColor Cyan
Get-ItemProperty $settingsKey | Select-Object radius, smallRadius, perCornerRadius, tooltipRadius, roundMaximizedAndSnapped
