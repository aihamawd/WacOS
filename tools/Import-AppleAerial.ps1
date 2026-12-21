param([Parameter(Mandatory=$true)][ValidatePattern('^[0-9A-Fa-f-]{36}$')][string]$Id,[ValidateSet('Import','Still','Live')][string]$Mode='Import')
$ErrorActionPreference='Stop'
$logDir = 'F:\WacOS-AuthUX\logs'
$logFile = 'F:\WacOS-AuthUX\logs\aerial-import-errors.log'
try {
$root=Join-Path $env:USERPROFILE 'Pictures\Wallpapers macOS'
$data=Get-Content (Join-Path $root 'Catalog\entries.json') -Raw|ConvertFrom-Json
$targetId=([string]$Id).Trim(); $asset=@($data.assets|Where-Object { $_.id -and ([string]$_.id).Trim() -ieq $targetId })
if($asset.Count -ne 1){throw "Unknown Apple asset: $targetId"}
$asset=$asset[0]
$label=if($asset.accessibilityLabel){[string]$asset.accessibilityLabel}else{$targetId};if(@($data.assets|Where-Object {$_.accessibilityLabel -eq $label}).Count -gt 1){$label+=" - "+$targetId.Substring(0,8)}
$name=($label -replace '[<>:"/\\|?*\x00-\x1f]','_').Trim().TrimEnd('.')
if(!$name -or $name.Length -gt 100){throw 'Invalid asset name'}
$catId=if($asset.categories -and $asset.categories.Count -gt 0){$asset.categories[0]}else{$null}
$category=if($catId){$data.categories|Where-Object {$_.id -eq $catId}|Select-Object -First 1}else{$null}
$catKey=if($category){$category.localizedNameKey}else{$null}
$dir=switch($catKey){
 'AerialCategoryLandscapes'{'Paisagem'};'AerialCategoryCities'{'Cidades'};'AerialCategoryUnderwater'{"Debaixo d'Agua"};'AerialCategorySpace'{'Terra'};'AerialCategoryMac'{'Mac'};default{'Paisagem'}
}
$stillDir=if($dir -eq 'Mac'){Join-Path $root 'Mac'}else{Join-Path $root "Aerials\$dir"}
$liveDir=Join-Path $root 'Aerials\Live';New-Item -ItemType Directory -Force $stillDir,$liveDir|Out-Null
$video=Join-Path $liveDir ($name+'.mov');$still=Join-Path $stillDir ($name+'.jpg')
$lock=Join-Path $root "Catalog\$Id.import.lock"
$lease=$null
try {
 $lease=[IO.File]::Open($lock,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
 if(!(Test-Path -LiteralPath $video)){
  $prop=$asset.PSObject.Properties|Where-Object {$_.Name -eq 'url-4K-SDR-240FPS'}|Select-Object -First 1
  if(!$prop){$prop=$asset.PSObject.Properties|Where-Object {$_.Name -like 'url-4K-SDR*'}|Select-Object -First 1}
  if(!$prop){throw 'No compatible Apple video URL'}
  $url=[Uri]$prop.Value
  if($url.Scheme -ne 'https' -or $url.Host -notin 'sylvan.apple.com','screensavers.scv.apple.com' -or $url.UserInfo -or $url.AbsoluteUri -match "['\r\n]"){throw 'Not an approved Apple HTTPS asset'}
  $part=$video+'.partial'
  # Direct native Windows curl.exe verified against Apple Root CA bundle (WSM-independent, resumes partials).
  $curl=Join-Path $env:SystemRoot 'System32\curl.exe'
  $ca=Join-Path $root 'Catalog\apple-roots.pem'
  if(!(Test-Path -LiteralPath $ca)){throw 'Apple Root CA bundle missing (Catalog\apple-roots.pem)'}
  $drive=[IO.Path]::GetPathRoot($part).Substring(0,1)
  $head=& $curl -fsSI --cacert $ca --connect-timeout 10 --max-time 15 $url.AbsoluteUri
  if($LASTEXITCODE){throw 'Apple CDN TLS/download route unavailable'}
  $line=@($head|Where-Object {$_ -match '^content-length:\s*\d+'})|Select-Object -Last 1
  if($line -notmatch '(\d+)\s*$'){throw 'Apple asset length unknown'}
  $size=[int64]$Matches[1]
  if($size -lt 1000000 -or $size -gt 2147483648){throw 'Asset exceeds 2 GiB per-download bound'}
  if((Get-PSDrive $drive).Free -lt ($size+1GB)){throw 'Insufficient disk space'}
  & $curl -fsS -C - --cacert $ca --connect-timeout 15 --speed-time 30 --speed-limit 10240 --max-time 900 --max-filesize $size --output $part $url.AbsoluteUri
  if($LASTEXITCODE -or !(Test-Path -LiteralPath $part) -or (Get-Item -LiteralPath $part).Length -ne $size){throw 'Download incomplete; partial preserved'}
  $probe=& ffprobe -v error -select_streams v:0 -show_entries stream=codec_name,width,height,duration -of json $part|ConvertFrom-Json
  if(!$probe.streams -or $probe.streams[0].width -lt 1920){throw 'Apple video validation failed'}
  Move-Item -LiteralPath $part -Destination $video
 }
 if(!(Test-Path -LiteralPath $still)){
  $temp=Join-Path $stillDir ($name+'.partial.jpg')
  & ffmpeg -hide_banner -loglevel error -n -ss 2 -i $video -frames:v 1 -q:v 2 $temp
  if($LASTEXITCODE -or !(Test-Path -LiteralPath $temp)){throw 'Full-resolution still generation failed'}
  Move-Item -LiteralPath $temp -Destination $still
 }
 $receipt=@{asset=$Id;name=$name;video=$video;still=$still;sha256=(Get-FileHash -LiteralPath $video).Hash;bytes=(Get-Item -LiteralPath $video).Length}
 $receipt|ConvertTo-Json|Set-Content (Join-Path $root "Catalog\$Id.import.json") -Encoding UTF8
 if($Mode -in 'Live','Still'){
  Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class WallpaperSet {
 [DllImport("user32.dll",CharSet=CharSet.Unicode,SetLastError=true)] public static extern bool SystemParametersInfo(uint a,uint b,string c,uint d);
 [DllImport("user32.dll",EntryPoint="SystemParametersInfoW",SetLastError=true)] public static extern bool SetFlag(uint a,uint b,IntPtr c,uint d);
}
"@
  $saver=Join-Path $env:LOCALAPPDATA 'Programs\WacOS\bin\WacOSAerial.scr'
  $state=Join-Path $env:APPDATA 'Shell\Aerial'
  $desktop='HKCU:\Control Panel\Desktop'
  if($Mode -eq 'Live'){
   if(!(Test-Path -LiteralPath $saver)){throw 'WacOS Aerial screen saver is missing'}
   $ff=(Get-Command ffmpeg.exe -ErrorAction Stop).Source
   $ffitem=Get-Item -LiteralPath $ff
   if($ffitem.Target){$ff=[string]@($ffitem.Target)[0]}
   if(!(Test-Path -LiteralPath $ff)){throw 'FFmpeg decoder unavailable'}
   New-Item -ItemType Directory -Force $state|Out-Null
   $previous=Get-ItemProperty $desktop
   if($previous.'SCRNSAVE.EXE' -ne $saver){
    @{path=$previous.'SCRNSAVE.EXE';active=$previous.ScreenSaveActive;secure=$previous.ScreenSaverIsSecure;timeout=$previous.ScreenSaveTimeOut}|ConvertTo-Json|Set-Content (Join-Path $state 'previous-saver.json') -Encoding UTF8
   }
   $selection=Join-Path $state 'selection.txt'
   $tmp=$selection+'.tmp';[IO.File]::WriteAllLines($tmp,[string[]]@($video,$ff),[Text.UTF8Encoding]::new($false));Move-Item -LiteralPath $tmp -Destination $selection -Force
   Remove-Item -LiteralPath (Join-Path $state 'pending-frame.txt') -ErrorAction SilentlyContinue
   Get-ChildItem -LiteralPath $state -Filter 'Frozen-*.jpg' -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
   try {
    $fi = Get-Item -LiteralPath $video
    $rawKey = ([IO.Path]::GetFullPath($video).ToLowerInvariant() + '|' + $fi.Length + '|' + $fi.LastWriteTimeUtc.Ticks)
    $sha = [Security.Cryptography.SHA256]::Create()
    $vhash = -join ($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($rawKey)) | ForEach-Object { $_.ToString('x2') })
    $rDir = 'F:\WacOS-AuthUX\state'; $cDir = 'F:\WacOS-AuthUX\cache'; New-Item -ItemType Directory -Force $rDir, $cDir | Out-Null
    $rFile = Join-Path $rDir 'aerial-resume.json'
    @{ videoPath = $video; videoHash = $vhash; lastPtsSec = 0; frameIndex = 0; durationSec = 0 } | ConvertTo-Json | Set-Content -LiteralPath $rFile -Encoding UTF8
    $dstProxy = Join-Path $cDir ($vhash.Substring(0,16) + '.mp4')
    if (-not (Test-Path -LiteralPath $dstProxy) -or (Get-Item -LiteralPath $dstProxy).Length -lt 102400) {
     $proxyExe = 'F:\WacOS-AuthUX\bin\WacOSAerialHandoff.exe'
     if (Test-Path -LiteralPath $proxyExe) { Start-Process -FilePath $proxyExe -ArgumentList @('--build-proxy', $video) | Out-Null }
    }
   } catch {}
   if(![WallpaperSet]::SystemParametersInfo(20,0,$still,3)){throw 'Windows wallpaper setting failed'}
   # Native screen saver, no credential collection and no modification to Win+L.
   Set-ItemProperty $desktop -Name 'SCRNSAVE.EXE' -Value $saver
   Set-ItemProperty $desktop -Name ScreenSaverIsSecure -Value '1'
   Set-ItemProperty $desktop -Name ScreenSaveActive -Value '1'
   [void][WallpaperSet]::SetFlag(17,1,[IntPtr]::Zero,3)
   [void][WallpaperSet]::SetFlag(119,1,[IntPtr]::Zero,3)
   Write-Host 'Aerial selected: plays as Windows screen saver, freezes the last displayed frame as wallpaper. Secure Windows sign-in remains native.'
  } else {
   if(![WallpaperSet]::SystemParametersInfo(20,0,$still,3)){throw 'Windows wallpaper setting failed'}
   Remove-Item -LiteralPath (Join-Path $state 'pending-frame.txt'), (Join-Path $state 'selection.txt') -ErrorAction SilentlyContinue
   $current=Get-ItemProperty $desktop
   $prior=Join-Path $state 'previous-saver.json'
   if($current.'SCRNSAVE.EXE' -eq $saver -and (Test-Path -LiteralPath $prior)){
    $old=Get-Content -LiteralPath $prior -Raw|ConvertFrom-Json
    if($old.path){Set-ItemProperty $desktop -Name 'SCRNSAVE.EXE' -Value $old.path}else{Remove-ItemProperty $desktop -Name 'SCRNSAVE.EXE' -ErrorAction SilentlyContinue}
    if($old.active -in '0','1'){Set-ItemProperty $desktop -Name ScreenSaveActive -Value $old.active;[void][WallpaperSet]::SetFlag(17,[uint32]$old.active,[IntPtr]::Zero,3)}
   }
  }
 }
 $receipt|ConvertTo-Json
}finally{if($lease){$lease.Dispose();Remove-Item -LiteralPath $lock -ErrorAction SilentlyContinue}}
} catch {
  New-Item -ItemType Directory -Force $logDir -ErrorAction SilentlyContinue | Out-Null
  $entry = '[{0}] Id={1} Mode={2} {3}' -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), $Id, $Mode, $_.Exception.Message
  Add-Content -LiteralPath $logFile -Value $entry -Encoding UTF8 -ErrorAction SilentlyContinue
  throw
}
