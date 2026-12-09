param(
   [string]$DistroName = "Ubuntu-26.04",
   [string]$LinuxHome = "",
   [string]$LinuxRoot = ""
)

$ErrorActionPreference = "Stop"

trap {
   Write-Error $_
   exit 1
}

$script:AssociationChangeCount = 0

function Copy-FileIfChanged {
   param(
      [Parameter(Mandatory = $true)][string]$Source,
      [Parameter(Mandatory = $true)][string]$Destination
   )
   if (
      (Test-Path -LiteralPath $Destination -PathType Leaf) -and
      (Get-FileHash -LiteralPath $Source -Algorithm SHA256).Hash -eq
         (Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash
   ) {
      return $false
   }
   Copy-Item -LiteralPath $Source -Destination $Destination -Force
   return $true
}

function Normalize-WslTarget {
   param([string]$RelativePath)
   $relative = $RelativePath -replace "/", "\"
   return "\\wsl.localhost\$DistroName$($LinuxRoot -replace '/', '\')\$relative"
}

function Assert-SymlinkCreationAvailable {
   if ($script:SymlinkCreationAvailable) {
      return
   }

   $probeTarget = Join-Path $env:TEMP "dotfiles-link-probe-target"
   $probeLink = Join-Path $env:TEMP "dotfiles-link-probe-link"

   Remove-Item -LiteralPath $probeLink -Force -ErrorAction SilentlyContinue
   New-Item -ItemType Directory -Force -Path $probeTarget | Out-Null

   try {
      New-Item -ItemType SymbolicLink -Path $probeLink -Target $probeTarget -ErrorAction Stop | Out-Null
   } catch {
      $script:UseConfigCopies = $true
      Write-Host "Windows symlinks are unavailable; maintaining backed-up configuration copies instead."
   } finally {
      Remove-Item -LiteralPath $probeLink -Force -ErrorAction SilentlyContinue
      Remove-Item -LiteralPath $probeTarget -Recurse -Force -ErrorAction SilentlyContinue
   }

   $script:SymlinkCreationAvailable = -not $script:UseConfigCopies
}

function Test-ConfigCopyCurrent {
   param([string]$Source, [string]$Destination)
   if (-not (Test-Path -LiteralPath $Destination)) { return $false }
   if (Test-Path -LiteralPath $Source -PathType Leaf) {
      return (Test-Path -LiteralPath $Destination -PathType Leaf) -and
         (Get-FileHash -LiteralPath $Source).Hash -eq (Get-FileHash -LiteralPath $Destination).Hash
   }
   if (-not (Test-Path -LiteralPath $Destination -PathType Container)) { return $false }
   $sourceFiles = @(Get-ChildItem -LiteralPath $Source -File -Recurse)
   $destinationFiles = @(Get-ChildItem -LiteralPath $Destination -File -Recurse)
   if ($sourceFiles.Count -ne $destinationFiles.Count) { return $false }
   foreach ($file in $sourceFiles) {
      $relative = $file.FullName.Substring($Source.TrimEnd('\').Length).TrimStart('\')
      $target = Join-Path $Destination $relative
      if (-not (Test-Path -LiteralPath $target -PathType Leaf) -or
         (Get-FileHash -LiteralPath $file.FullName).Hash -ne (Get-FileHash -LiteralPath $target).Hash) {
         return $false
      }
   }
   return $true
}

function Set-Symlink {
   param(
      [string]$Name,
      [string]$LinkPath,
      [string]$TargetPath
   )

   $parent = Split-Path -Parent $LinkPath
   if ($parent -and -not (Test-Path -LiteralPath $parent)) {
      New-Item -ItemType Directory -Force -Path $parent | Out-Null
   }

   $existing = Get-Item -LiteralPath $LinkPath -Force -ErrorAction SilentlyContinue
   if ($existing -and $existing.LinkType -eq "SymbolicLink") {
      $normalizedTarget = $TargetPath.TrimEnd("\")
      $existingTargets = @($existing.Target | ForEach-Object {
         $target = [string]$_
         if ($target.StartsWith("UNC\")) {
            $target = "\\" + $target.Substring(4)
         } elseif ($target.StartsWith("\??\UNC\")) {
            $target = "\\" + $target.Substring(8)
         }
         $target.TrimEnd("\")
      })
      if ($existingTargets -contains $normalizedTarget) {
         return
      }
   }

   if ($existing -and -not $existing.LinkType -and (Test-ConfigCopyCurrent $TargetPath $LinkPath)) {
      return
   }
   if (-not $script:UseConfigCopies) { Assert-SymlinkCreationAvailable }

   if ($existing) {
      $stamp = (Get-Date -Format "yyyyMMddHHmmssfff") + "-" + [guid]::NewGuid().ToString("N").Substring(0, 8)
      $backupRoot = Join-Path $env:USERPROFILE ".backup_dotfiles\windows-$stamp"
      New-Item -ItemType Directory -Force -Path $backupRoot | Out-Null
      $backupName = ($Name -replace '[^A-Za-z0-9._-]', '-')
      $backupPath = Join-Path $backupRoot $backupName
      $resolvedLink = [System.IO.Path]::GetFullPath($LinkPath)
      $userRoot = [System.IO.Path]::GetFullPath($env:USERPROFILE).TrimEnd('\') + '\'
      if (-not $resolvedLink.StartsWith($userRoot, [StringComparison]::OrdinalIgnoreCase)) {
         throw "Refusing to move a configuration outside the Windows user profile: $resolvedLink"
      }
      Move-Item -LiteralPath $LinkPath -Destination $backupPath -Force
      Write-Host "Backed up $Name to $backupPath"
   }

   if ($script:UseConfigCopies) {
      Copy-Item -LiteralPath $TargetPath -Destination $LinkPath -Recurse -Force
      Write-Host "Copied $Name"
      return
   }
   Write-Host "Linking $Name"
   New-Item -ItemType SymbolicLink -Path $LinkPath -Target $TargetPath | Out-Null
}

function Set-RegistryString {
   param(
      [string]$Path,
      [string]$Name,
      [string]$Value
   )

   $pathExists = Test-Path -LiteralPath $Path
   if (-not $pathExists) {
      New-Item -Path $Path -Force | Out-Null
   }
   $current = if ($Name) {
      Get-ItemPropertyValue -Path $Path -Name $Name -ErrorAction SilentlyContinue
   } else {
      (Get-Item -LiteralPath $Path).GetValue("")
   }
   if ($pathExists -and $current -ceq $Value) {
      return
   }
   if ($Name) {
      Set-ItemProperty -Path $Path -Name $Name -Value $Value
   } else {
      Set-Item -Path $Path -Value $Value
   }
   $script:AssociationChangeCount++
}

function Set-RegistryKeyValue {
   param(
      [Parameter(Mandatory = $true)]$Key,
      [Parameter(Mandatory = $true)][AllowEmptyString()][string]$Name,
      [Parameter(Mandatory = $true)]$Value,
      [Microsoft.Win32.RegistryValueKind]$Kind = [Microsoft.Win32.RegistryValueKind]::String
   )

   $exists = $Key.GetValueNames() -contains $Name
   if ($exists) {
      $current = $Key.GetValue($Name, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
      $equal = if ($current -is [byte[]] -and $Value -is [byte[]]) {
         [Convert]::ToBase64String($current) -ceq [Convert]::ToBase64String($Value)
      } else {
         $current -ceq $Value
      }
      if ($equal) {
         return $false
      }
   }
   $Key.SetValue($Name, $Value, $Kind)
   $script:AssociationChangeCount++
   return $true
}

function Convert-PngToIco {
   param(
      [string]$PngPath,
      [string]$IcoPath
   )

   $sizes = @(16, 24, 32, 48, 64, 128)
   $images = New-Object 'System.Collections.Generic.List[byte[]]'
   $source = New-Object System.Drawing.Bitmap($PngPath)
   try {
      foreach ($size in $sizes) {
         $bitmap = New-Object System.Drawing.Bitmap($size, $size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
         $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
         $memoryStream = New-Object System.IO.MemoryStream
         $imageWriter = New-Object System.IO.BinaryWriter($memoryStream)
         try {
            $graphics.Clear([System.Drawing.Color]::Transparent)
            $graphics.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
            $graphics.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
            $graphics.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
            $graphics.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
            $graphics.DrawImage($source, 0, 0, $size, $size)

            $maskRowBytes = [int]([Math]::Ceiling($size / 32.0) * 4)
            $pixelBytes = $size * $size * 4
            $imageWriter.Write([uint32]40)
            $imageWriter.Write([int32]$size)
            $imageWriter.Write([int32]($size * 2))
            $imageWriter.Write([uint16]1)
            $imageWriter.Write([uint16]32)
            $imageWriter.Write([uint32]0)
            $imageWriter.Write([uint32]$pixelBytes)
            $imageWriter.Write([int32]0)
            $imageWriter.Write([int32]0)
            $imageWriter.Write([uint32]0)
            $imageWriter.Write([uint32]0)

            for ($y = $size - 1; $y -ge 0; $y--) {
               for ($x = 0; $x -lt $size; $x++) {
                  $color = $bitmap.GetPixel($x, $y)
                  $imageWriter.Write([byte]$color.B)
                  $imageWriter.Write([byte]$color.G)
                  $imageWriter.Write([byte]$color.R)
                  $imageWriter.Write([byte]$color.A)
               }
            }

            for ($y = $size - 1; $y -ge 0; $y--) {
               $mask = New-Object byte[] $maskRowBytes
               for ($x = 0; $x -lt $size; $x++) {
                  if ($bitmap.GetPixel($x, $y).A -lt 128) {
                     $byteIndex = [int][Math]::Floor($x / 8.0)
                     $mask[$byteIndex] = [byte]($mask[$byteIndex] -bor (0x80 -shr ($x % 8)))
                  }
               }
               $imageWriter.Write($mask)
            }
            $imageWriter.Flush()
            $images.Add($memoryStream.ToArray())
         } finally {
            $imageWriter.Dispose()
            $graphics.Dispose()
            $bitmap.Dispose()
         }
      }
   } finally {
      $source.Dispose()
   }

   $output = [System.IO.File]::Create($IcoPath)
   $writer = New-Object System.IO.BinaryWriter($output)
   try {
      $writer.Write([uint16]0)
      $writer.Write([uint16]1)
      $writer.Write([uint16]$images.Count)
      $offset = 6 + (16 * $images.Count)
      for ($index = 0; $index -lt $images.Count; $index++) {
         $size = $sizes[$index]
         $bytes = $images[$index]
         $writer.Write([byte]$size)
         $writer.Write([byte]$size)
         $writer.Write([byte]0)
         $writer.Write([byte]0)
         $writer.Write([uint16]1)
         $writer.Write([uint16]32)
         $writer.Write([uint32]$bytes.Length)
         $writer.Write([uint32]$offset)
         $offset += $bytes.Length
      }
      foreach ($bytes in $images) {
         $writer.Write($bytes)
      }
   } finally {
      $writer.Dispose()
   }
}

function Build-NvimLauncher {
   param(
      [string]$SourcePath,
      [string]$DestinationDirectory
   )

   $iconPath = Join-Path $DestinationDirectory "NvimWSL.ico"
   $iconPngPath = Join-Path $DestinationDirectory "Neovim.png"
   $launcherPath = Join-Path $DestinationDirectory "NvimWSL.exe"
   $temporaryLauncher = Join-Path $DestinationDirectory "NvimWSL.build.exe"
   $sourceStamp = Join-Path $DestinationDirectory "NvimWSL.source.sha256"
   $sourceHash = (Get-FileHash -LiteralPath $SourcePath -Algorithm SHA256).Hash
   if (
      (Test-Path -LiteralPath $launcherPath -PathType Leaf) -and
      (Test-Path -LiteralPath $iconPath -PathType Leaf) -and
      (Test-Path -LiteralPath $sourceStamp -PathType Leaf) -and
      (Get-Content -LiteralPath $sourceStamp -Raw).Trim() -eq $sourceHash
   ) {
      return $launcherPath
   }

   Add-Type -AssemblyName System.Drawing
   # Official Neovim runtime icon:
   $iconUrl = "https://raw.githubusercontent.com/neovim/neovim/master/runtime/nvim.png"
   $iconSha256 = "E6E68A31327F67C24F5FCBEA175B13862275363C2E7B0A5999781104C8658C16"
   $currentIconHash = if (Test-Path -LiteralPath $iconPngPath) {
      (Get-FileHash -LiteralPath $iconPngPath -Algorithm SHA256).Hash
   } else {
      ""
   }
   if ($currentIconHash -ne $iconSha256) {
      Invoke-WebRequest -UseBasicParsing -Uri $iconUrl -OutFile $iconPngPath
   }
   $downloadedIconHash = (Get-FileHash -LiteralPath $iconPngPath -Algorithm SHA256).Hash
   if ($downloadedIconHash -ne $iconSha256) {
      throw "The downloaded Neovim icon failed SHA-256 verification."
   }

   Convert-PngToIco $iconPngPath $iconPath

   Remove-Item -LiteralPath $temporaryLauncher -Force -ErrorAction SilentlyContinue
   $compilerParameters = New-Object System.CodeDom.Compiler.CompilerParameters
   $compilerParameters.GenerateExecutable = $true
   $compilerParameters.OutputAssembly = $temporaryLauncher
   $compilerParameters.CompilerOptions = "/target:winexe /win32icon:$iconPath"
   $compilerParameters.ReferencedAssemblies.Add("System.dll") | Out-Null
   Add-Type -Path $SourcePath -CompilerParameters $compilerParameters
   Move-Item -LiteralPath $temporaryLauncher -Destination $launcherPath -Force
   Set-Content -LiteralPath $sourceStamp -Value $sourceHash -Encoding ASCII
   return $launcherPath
}

function Register-TextEditorOpenWith {
   param(
      [string]$ProgId,
      [string]$ExecutableName,
      [string]$ExecutablePath,
      [string]$Command,
      [string]$IconPath,
      [string]$Label,
      [string]$Description,
      [string]$ContextMenuName,
      [string]$ContextMenuVerb
   )

   $changeCountBefore = $script:AssociationChangeCount
   $classes = "HKCU:\Software\Classes"
   $progIdPath = Join-Path $classes $ProgId

   Set-RegistryString $progIdPath "" "$Label text file"
   Set-RegistryString (Join-Path $progIdPath "DefaultIcon") "" "$IconPath,0"
   Set-RegistryString (Join-Path $progIdPath "Application") "ApplicationName" $Label
   Set-RegistryString (Join-Path $progIdPath "Application") "ApplicationIcon" "$IconPath,0"
   Set-RegistryString (Join-Path $progIdPath "shell\open\command") "" $Command

   $applicationRegistryPath = Join-Path $classes "Applications\$ExecutableName"
   Set-RegistryString $applicationRegistryPath "FriendlyAppName" $Label
   Set-RegistryString $applicationRegistryPath "ApplicationName" $Label
   Set-RegistryString $applicationRegistryPath "ApplicationDescription" $Description
   Set-RegistryString (Join-Path $applicationRegistryPath "DefaultIcon") "" "$IconPath,0"
   Set-RegistryString (Join-Path $applicationRegistryPath "shell\open\command") "" $Command

   $appPathsPath = "HKCU:\Software\Microsoft\Windows\CurrentVersion\App Paths\$ExecutableName"
   Set-RegistryString $appPathsPath "" $ExecutablePath
   Set-RegistryString $appPathsPath "Path" (Split-Path -Parent $ExecutablePath)

   $contextMenu = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey("Software\Classes\*\shell\$ContextMenuName")
   try {
      $null = Set-RegistryKeyValue -Key $contextMenu -Name "MUIVerb" -Value $ContextMenuVerb
      $null = Set-RegistryKeyValue -Key $contextMenu -Name "Icon" -Value "$IconPath,0"
      $contextCommand = $contextMenu.CreateSubKey("command")
      try {
         $null = Set-RegistryKeyValue -Key $contextCommand -Name "" -Value $Command
      } finally {
         $contextCommand.Dispose()
      }
   } finally {
      $contextMenu.Dispose()
   }

   $textExtensions = @(
      ".adoc", ".asm", ".astro", ".bash", ".bat", ".bib", ".c", ".cc", ".cfg", ".cjs",
      ".clj", ".cljc", ".cljs", ".cmake", ".cmd", ".conf", ".config", ".cpp", ".cs", ".css",
      ".cts", ".csv", ".cxx", ".dart", ".diff", ".dockerfile", ".edn", ".env", ".erl", ".ex",
      ".exs", ".fish", ".fs", ".fsx", ".gitattributes", ".gitignore", ".gitmodules", ".go", ".gradle",
      ".graphql", ".groovy", ".gql", ".h", ".hcl", ".hpp", ".hrl", ".hs", ".htm", ".html",
      ".http", ".ini", ".java", ".js", ".json", ".json5", ".jsonc", ".jsx", ".kt", ".kts",
      ".less", ".lhs", ".lock", ".log", ".lua", ".m", ".markdown", ".md", ".mjs", ".ml",
      ".mli", ".mts", ".nix", ".patch", ".php", ".pl", ".pm", ".properties", ".proto", ".ps1",
      ".psd1", ".psm1", ".py", ".pyi", ".r", ".rb", ".reg", ".rest", ".rst", ".rs",
      ".s", ".sass", ".scala", ".scss", ".sh", ".sql", ".svelte", ".svg", ".swift", ".tex",
      ".text", ".tf", ".tfvars", ".toml", ".ts", ".tsv", ".tsx", ".txt", ".vim", ".vue",
      ".xml", ".xsl", ".xslt", ".yaml", ".yml", ".zig", ".zsh"
   )

   foreach ($extension in $textExtensions) {
      $subKey = "Software\Classes\$extension\OpenWithProgids"
      $key = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey($subKey)
      try {
         $null = Set-RegistryKeyValue `
            -Key $key `
            -Name $ProgId `
            -Value (New-Object byte[] 0) `
            -Kind ([Microsoft.Win32.RegistryValueKind]::None)
      } finally {
         $key.Dispose()
      }

      $openWithList = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey("Software\Classes\$extension\OpenWithList\$ExecutableName")
      $openWithList.Dispose()
      Set-RegistryString (Join-Path $applicationRegistryPath "SupportedTypes") $extension ""
   }

   if (
      $script:AssociationChangeCount -gt $changeCountBefore -and
      -not ([System.Management.Automation.PSTypeName]"Dotfiles.AssociationNotifier").Type
   ) {
      Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
namespace Dotfiles {
   public static class AssociationNotifier {
      [DllImport("shell32.dll")]
      public static extern void SHChangeNotify(uint eventId, uint flags, IntPtr item1, IntPtr item2);
   }
}
'@
   }
   if ($script:AssociationChangeCount -gt $changeCountBefore) {
      [Dotfiles.AssociationNotifier]::SHChangeNotify(0x08000000, 0, [IntPtr]::Zero, [IntPtr]::Zero)
      & "$env:SystemRoot\System32\ie4uinit.exe" -show
      Write-Host "Updated $Label registration for $($textExtensions.Count) text-oriented file extensions."
   } else {
      Write-Host "$Label registration is current."
   }
}

if (-not $LinuxHome) {
   $LinuxHome = (& wsl.exe -d $DistroName -e sh -lc 'printf %s "$HOME"') -replace "`0", ""
   $LinuxHome = $LinuxHome.Trim()
   if (-not $LinuxHome.StartsWith("/")) {
      throw "Could not detect the default Linux home for '$DistroName'. Pass -LinuxHome explicitly."
   }
}

if (-not $LinuxRoot) {
   $LinuxRoot = "$LinuxHome/.dotfiles"
}

Set-Symlink "WezTerm config" (Join-Path $env:USERPROFILE ".wezterm.lua") (Normalize-WslTarget ".wezterm.lua")
Set-Symlink "WezTerm directory" (Join-Path $env:USERPROFILE ".wezterm") (Normalize-WslTarget "wezterm")
Set-Symlink "Neovim config" (Join-Path $env:LOCALAPPDATA "nvim") (Normalize-WslTarget "nvim")
Set-Symlink "Komorebi config" (Join-Path $env:USERPROFILE "komorebi.json") (Normalize-WslTarget "komorebi/komorebi.json")
Set-Symlink "whkd config" (Join-Path $env:USERPROFILE ".config\whkdrc") (Normalize-WslTarget "komorebi/whkdrc")

$launcherDirectory = Join-Path $env:LOCALAPPDATA "NvimWSL"
New-Item -ItemType Directory -Force -Path $launcherDirectory | Out-Null
[System.IO.File]::WriteAllText((Join-Path $launcherDirectory "source-root.txt"), $LinuxRoot)
$launcherScript = Join-Path $launcherDirectory "open-in-nvim.ps1"
$null = Copy-FileIfChanged -Source (Join-Path $PSScriptRoot "open-in-nvim.ps1") -Destination $launcherScript
$launcherPath = Build-NvimLauncher `
   (Join-Path $PSScriptRoot "NvimWSL.cs") `
   $launcherDirectory
$nvimCommand = '"{0}" "%1"' -f $launcherPath
Register-TextEditorOpenWith `
   -ProgId "NvimWSL.Text" `
   -ExecutableName "NvimWSL.exe" `
   -ExecutablePath $launcherPath `
   -Command $nvimCommand `
   -IconPath ([System.IO.Path]::ChangeExtension($launcherPath, ".ico")) `
   -Label "Neovim (WSL)" `
   -Description "Open text files in Neovim inside $DistroName WSL" `
   -ContextMenuName "NvimWSL" `
   -ContextMenuVerb "Edit with Neovim (WSL)"

$neovide = (Get-Command neovide.exe -ErrorAction SilentlyContinue).Source
if (-not $neovide) {
   $neovide = Join-Path $env:ProgramFiles "Neovide\neovide.exe"
}
if (-not (Test-Path -LiteralPath $neovide)) {
   throw "Neovide was not found after Windows package reconciliation."
}
$neovideConfigDirectory = Join-Path $env:APPDATA "neovide"
New-Item -ItemType Directory -Force -Path $neovideConfigDirectory | Out-Null
$neovideConfig = Get-Content -LiteralPath (Normalize-WslTarget "neovide/windows-wsl.toml") -Raw
$neovideConfig = $neovideConfig -replace '(?m)^neovim-bin = .*$', ('neovim-bin = "{0}/scripts/windows/nvim-wsl.sh"' -f $LinuxRoot)
[System.IO.File]::WriteAllText((Join-Path $neovideConfigDirectory "config.toml"), $neovideConfig, (New-Object System.Text.UTF8Encoding($false)))
$neovideLauncherDirectory = Join-Path $env:LOCALAPPDATA "NeovideWSL"
New-Item -ItemType Directory -Force -Path $neovideLauncherDirectory | Out-Null
$null = Copy-FileIfChanged `
   -Source (Join-Path $PSScriptRoot "open-in-neovide.ps1") `
   -Destination (Join-Path $neovideLauncherDirectory "open-in-neovide.ps1")
$neovideCommand = '"{0}" --wsl "%1"' -f $neovide
Register-TextEditorOpenWith `
   -ProgId "NeovideWSL.Text" `
   -ExecutableName "neovide.exe" `
   -ExecutablePath $neovide `
   -Command $neovideCommand `
   -IconPath $neovide `
   -Label "Neovide (WSL)" `
   -Description "Open text files in Neovide using Neovim inside $DistroName WSL" `
   -ContextMenuName "NeovideWSL" `
   -ContextMenuVerb "Edit with Neovide (WSL)"

Write-Host "Windows links and editor integrations now point at $DistroName."
