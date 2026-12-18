#requires -Version 5.1
<#
.SYNOPSIS
Installs or updates Strata on Windows, asking before each step.

.DESCRIPTION
Run from an elevated Windows PowerShell 5.1 window. Pass -WhatIf to print the
plan without changing anything, or -ReleaseDir to name the built release folder.
#>
[CmdletBinding(SupportsShouldProcess = $true, ConfirmImpact = 'High')]
param(
    [string]$ReleaseDir = ''
)

Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'

$Script:DryRun = [bool]$WhatIfPreference
$Script:ProgramDir = Join-Path $env:ProgramFiles 'Strata\program'
$Script:ProgramParent = Split-Path -Parent $Script:ProgramDir
$Script:StateRoot = Join-Path $env:ProgramData 'Strata'
$Script:ConfigPath = Join-Path $Script:StateRoot 'strata.conf'
$Script:TaskName = 'Strata Server'
$Script:ServiceAccountName = 'StrataSvc'
$Script:ServiceDisplayName = 'STRATA\StrataSvc'
$Script:ChangeLog = New-Object 'System.Collections.Generic.List[string]'
$Script:StateMarkerName = '.installer-owned'
$Script:BackupDir = Join-Path $Script:StateRoot 'backups'
$Script:AdministratorsSid = 'S-1-5-32-544'
$Script:SystemSid = 'S-1-5-18'
$Script:TrustedInstallerSid = 'S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464'
$Script:UsersSid = 'S-1-5-32-545'

# SHA-256 hashes of the official EDB PostgreSQL for Windows installer files this script may run.
# Key: the exact installer file name from the HTTPS URL or local path. Value: 64 hexadecimal digits.
# OWNER MUST FILL: replace the placeholder with the SHA-256 of the exact installer version you will use.
# Until it is filled, every download or local installer is refused.
$Script:PostgresInstallerHashes = @{
    'postgresql-17.2-1-windows-x64.exe' = 'OWNER-MUST-FILL-THE-SHA256-OF-THIS-FILE'
}
$Script:PostgresSignerSubject = 'CN=EnterpriseDB Corporation, O=EnterpriseDB Corporation, L=Bedford, S=Massachusetts, C=US'

$Script:Committed = $false
$Script:TransactionStarted = $false
$Script:RollbackDone = $false
$Script:MigrationMayHaveRun = $false
$Script:BackupFiles = New-Object 'System.Collections.Generic.List[string]'
$Script:TaskActionTemporary = $false
$Script:TaskOriginalSettings = $null

$Script:ConfigKeys = @(
    'db_host', 'db_port', 'db_user', 'db_password', 'db_sslmode',
    'db_name', 'dbfilter', 'list_db',
    'redis_url', 'redis_user', 'redis_password', 'redis_ca_file',
    'http_interface', 'http_port', 'https',
    'certificate', 'certificate_key',
    'acme_directory', 'acme_names', 'acme_email', 'acme_agree_terms',
    'data_dir', 'files_dir', 'secrets_dir', 'addons_path', 'client_dir',
    'limit_time_real', 'limit_memory_mb', 'max_cron_threads',
    'sentry_dsn', 'monitor_url', 'monitor_key', 'monitor_name'
)
$Script:Plan = @{}
$Script:Existing = @{}
$Script:ExistingAdminHash = ''
$Script:ExistingConfig = $false
$Script:ExistingProgram = $false
$Script:ExistingService = $false
$Script:ConfigDirty = $false
$Script:ChangeAdmin = $false
$Script:NewAdminPassword = ''
$Script:TemporaryConfig = ''
$Script:RestoreConfigPath = ''
$Script:StagedProgram = ''
$Script:ProgramSwitch = $null
$Script:ConfigApplied = $false
$Script:OldConfigText = $null
$Script:HadOldConfig = $false
$Script:FreshServiceRegistered = $false
$Script:ServiceAccountSid = ''
$Script:ServiceAccountCreated = $false
$Script:ServiceTouched = $false
$Script:ServiceWasRunning = $false
$Script:PostgresRoleCreated = $false
$Script:PostgresDatabaseCreated = $false
$Script:AclLogged = @{}

# Writes one line to the change summary.
function Add-Change {
    param([string]$Text)
    $Script:ChangeLog.Add($Text) | Out-Null
}

# Prints the changes made during this run.
function Show-Changes {
    Write-Host ''
    Write-Host 'Changes made by this run:'
    if ($Script:ChangeLog.Count -eq 0) {
        Write-Host '  (none)'
    } else {
        foreach ($Item in $Script:ChangeLog) {
            Write-Host "  - $Item"
        }
    }
}

# Converts a SecureString to a plain string without showing or logging it.
function Read-SecureStringPlain {
    param([Security.SecureString]$Secure)
    $Pointer = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($Secure)
    try {
        return [Runtime.InteropServices.Marshal]::PtrToStringBSTR($Pointer)
    } finally {
        [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($Pointer)
    }
}

# Whether a value holds only the printable ASCII characters 0x21 to 0x7E, without spaces.
function Test-PrintableAscii {
    param([string]$Text)
    return ($Text -match '^[\x21-\x7E]+$')
}

# Makes a SCRAM-SHA-256 password verifier with .NET's PBKDF2-HMAC-SHA-256 and HMAC-SHA-256.
function Get-ScramSha256Verifier {
    param([string]$Password, [byte[]]$Salt = $null, [int]$Iterations = 4096)
    if (-not (Test-PrintableAscii $Password)) {
        throw 'Database passwords must use only printable ASCII characters without spaces (0x21 to 0x7E): PostgreSQL normalizes other characters before hashing, so the SCRAM-SHA-256 verifier would not match.'
    }
    $SaltBytes = $Salt
    if ($null -eq $SaltBytes) {
        $SaltBytes = New-Object byte[] 16
        $Rng = [Security.Cryptography.RandomNumberGenerator]::Create()
        try { $Rng.GetBytes($SaltBytes) } finally { $Rng.Dispose() }
    }
    $Kdf = [Security.Cryptography.Rfc2898DeriveBytes]::new(
        $Password, [byte[]]$SaltBytes, $Iterations, [Security.Cryptography.HashAlgorithmName]::SHA256)
    try { $SaltedPassword = $Kdf.GetBytes(32) } finally { $Kdf.Dispose() }
    $Hmac = [Security.Cryptography.HMACSHA256]::new()
    $Hmac.Key = [byte[]]$SaltedPassword
    try { $ClientKey = $Hmac.ComputeHash([Text.Encoding]::UTF8.GetBytes('Client Key')) } finally { $Hmac.Dispose() }
    $Sha = [Security.Cryptography.SHA256]::Create()
    try { $StoredKey = $Sha.ComputeHash([byte[]]$ClientKey) } finally { $Sha.Dispose() }
    $ServerHmac = [Security.Cryptography.HMACSHA256]::new()
    $ServerHmac.Key = [byte[]]$SaltedPassword
    try { $ServerKey = $ServerHmac.ComputeHash([Text.Encoding]::UTF8.GetBytes('Server Key')) } finally { $ServerHmac.Dispose() }
    return ('SCRAM-SHA-256$' + [string]$Iterations + ':' + [Convert]::ToBase64String($SaltBytes) + '$' +
        [Convert]::ToBase64String($StoredKey) + ':' + [Convert]::ToBase64String($ServerKey))
}

# Refuses to continue unless the verifier matches the RFC 7677 example vector.
function Assert-ScramSelfCheck {
    $Salt = [Convert]::FromBase64String('W22ZaJ0SNY7soEsUEjb6gQ==')
    $Got = Get-ScramSha256Verifier -Password 'pencil' -Salt $Salt -Iterations 4096
    $Expected = 'SCRAM-SHA-256$4096:W22ZaJ0SNY7soEsUEjb6gQ==$WG5d8oPm3OtcPnkdi4Uo7BkeZkBFzpcXkuLmtbsT4qY=:wfPLwcE6nTWhTAmQ7tl2KeoiWGPlZqQxSrmfPwDl2dU='
    if ($Got -cne $Expected) {
        throw 'The PostgreSQL SCRAM-SHA-256 verifier self-check did not match RFC 7677; refusing to continue.'
    }
}

# Makes a random password from 32 random bytes as base64url, with a fixed prefix that supplies the upper-case,
# lower-case, digit and symbol Windows local accounts require.
function New-RandomPassword {
    $Bytes = New-Object byte[] 32
    $Rng = [Security.Cryptography.RandomNumberGenerator]::Create()
    try { $Rng.GetBytes($Bytes) } finally { $Rng.Dispose() }
    $Text = [Convert]::ToBase64String($Bytes).Replace('+', '-').Replace('/', '_').TrimEnd('=')
    return 'Aa1-' + $Text
}

# Reads one hidden line.
function Read-HiddenLine {
    param([string]$Prompt)
    $Secure = Read-Host -Prompt $Prompt -AsSecureString
    return (Read-SecureStringPlain $Secure)
}

# Reads a new secret twice, hidden, and checks its basic shape before accepting it.
function Read-NewSecret {
    param(
        [string]$Prompt,
        [int]$Minimum = 1,
        [switch]$PrintableOnly
    )
    while ($true) {
        $First = Read-HiddenLine $Prompt
        if ([string]::IsNullOrEmpty($First)) {
            Write-Warning 'A value is needed.'
            continue
        }
        if ($First.Length -lt $Minimum) {
            Write-Warning ("Use at least {0} characters." -f $Minimum)
            continue
        }
        if ($First -match '[\x00-\x1F\x7F]') {
            Write-Warning 'Use one line without control characters.'
            continue
        }
        if ($First -ne $First.Trim()) {
            Write-Warning 'Do not start or end the value with spaces.'
            continue
        }
        if ($PrintableOnly -and -not (Test-PrintableAscii $First)) {
            Write-Warning 'Use printable ASCII characters without spaces (0x21 to 0x7E).'
            continue
        }
        $Second = Read-HiddenLine 'the same again'
        if ($First -cne $Second) {
            Write-Warning 'The two values were not the same.'
            continue
        }
        return $First
    }
}

# Reads a secret that may already exist: Enter keeps it, and '-' clears it when allowed.
function Read-SecretValue {
    param(
        [string]$Prompt,
        [string]$Current = '',
        [int]$Minimum = 0,
        [switch]$AllowClear,
        [switch]$PrintableOnly
    )
    if ($PrintableOnly -and $Current -ne '' -and -not (Test-PrintableAscii $Current)) {
        Write-Warning 'The current value cannot be kept: use only printable ASCII characters without spaces (0x21 to 0x7E).'
        $Current = ''
    }
    while ($true) {
        if ($Current) {
            $Hint = "$Prompt [Enter keeps the current value"
            if ($AllowClear) { $Hint += '; type - to clear' }
            $Hint += ']'
            $First = Read-HiddenLine $Hint
            if ($First -eq '') { return $Current }
            if ($First -eq '-' -and $AllowClear) { return '' }
        } else {
            $Hint = "$Prompt"
            if ($AllowClear) { $Hint += ' [blank leaves it empty]' }
            $First = Read-HiddenLine $Hint
            if ($First -eq '' -and $AllowClear) { return '' }
        }
        if ([string]::IsNullOrEmpty($First)) {
            Write-Warning 'A value is needed.'
            continue
        }
        if ($First.Length -lt $Minimum) {
            Write-Warning ("Use at least {0} characters." -f $Minimum)
            continue
        }
        if ($First -match '[\x00-\x1F\x7F]' -or $First -ne $First.Trim()) {
            Write-Warning 'Use one line without control characters or surrounding spaces.'
            continue
        }
        if ($PrintableOnly -and -not (Test-PrintableAscii $First)) {
            Write-Warning 'Use printable ASCII characters without spaces (0x21 to 0x7E).'
            continue
        }
        $Second = Read-HiddenLine 'the same again'
        if ($First -cne $Second) {
            Write-Warning 'The two values were not the same.'
            continue
        }
        return $First
    }
}

# Asks a yes/no question and shows the default.
function Read-YesNo {
    param([string]$Prompt, [bool]$Default = $false)
    $Suffix = if ($Default) { '[Y/n]' } else { '[y/N]' }
    while ($true) {
        $Answer = Read-Host "$Prompt $Suffix"
        if ([string]::IsNullOrWhiteSpace($Answer)) {
            return $Default
        }
        switch -Regex ($Answer.Trim()) {
            '^(y|yes)$' { return $true }
            '^(n|no)$' { return $false }
            default { Write-Warning 'Answer yes or no.' }
        }
    }
}

# Reads one non-secret line with a shown default.
function Read-TextValue {
    param(
        [string]$Prompt,
        [string]$Default = '',
        [switch]$AllowEmpty,
        [switch]$Clearable,
        [switch]$AbsolutePath
    )
    while ($true) {
        $Shown = $Default
        if ($Shown) {
            $Answer = Read-Host "$Prompt [$Shown]"
        } else {
            $Answer = Read-Host $Prompt
        }
        if ($Answer -eq '') {
            $Value = $Default
        } else {
            $Value = $Answer.Trim()
        }
        if ($Value -eq '-' -and $Clearable) { return '' }
        if ([string]::IsNullOrEmpty($Value) -and -not $AllowEmpty) {
            Write-Warning 'A value is needed.'
            continue
        }
        if ($Value -match '[\r\n]') {
            Write-Warning 'Use one line.'
            continue
        }
        if ($AbsolutePath -and $Value -ne '' -and -not [IO.Path]::IsPathRooted($Value)) {
            Write-Warning 'Give a full path.'
            continue
        }
        return $Value
    }
}

# Reads a whole number inside the range Strata accepts.
function Read-WholeNumber {
    param([string]$Prompt, [int]$Default, [int]$Least, [int]$Most)
    while ($true) {
        $Text = Read-TextValue $Prompt ([string]$Default)
        $Number = 0
        if ([int]::TryParse($Text, [ref]$Number) -and $Number -ge $Least -and $Number -le $Most) {
            return $Number
        }
        Write-Warning ("Give a whole number from {0} to {1}." -f $Least, $Most)
    }
}

# Reads one of a fixed set of words.
function Read-Choice {
    param([string]$Prompt, [string[]]$Choices, [string]$Default)
    while ($true) {
        $Shown = $Choices -join ', '
        $Answer = Read-Host "$Prompt ($Shown) [$Default]"
        if ([string]::IsNullOrWhiteSpace($Answer)) { $Answer = $Default }
        $Answer = $Answer.Trim().ToLowerInvariant()
        foreach ($Choice in $Choices) {
            if ($Choice.ToLowerInvariant() -eq $Answer) { return $Choice.ToLowerInvariant() }
        }
        Write-Warning ("Choose one of: {0}." -f ($Choices -join ', '))
    }
}

# Quotes one argument for a Windows command line.
function Quote-Argument {
    param([string]$Argument)
    if ($Argument -eq '') { return '""' }
    if ($Argument -notmatch '[\s"]') { return $Argument }
    $Escaped = $Argument -replace '(\\*)"', '$1$1\"'
    $Escaped = $Escaped -replace '(\\+)$', '$1$1'
    return '"' + $Escaped + '"'
}

# Joins arguments into one Windows command line.
function Join-Arguments {
    param([string[]]$Arguments)
    return (($Arguments | ForEach-Object { Quote-Argument $_ }) -join ' ')
}

# Runs a short helper program, optionally with hidden standard input, and captures its output.
function Invoke-CapturedProcess {
    param(
        [string]$FilePath,
        [string[]]$Arguments = @(),
        [string]$StandardInput = '',
        [hashtable]$Environment = @{},
        [string]$WorkingDirectory = ''
    )
    $Info = New-Object System.Diagnostics.ProcessStartInfo
    $Info.FileName = $FilePath
    $Info.Arguments = Join-Arguments $Arguments
    $Info.UseShellExecute = $false
    $Info.CreateNoWindow = $true
    if ($WorkingDirectory -ne '') { $Info.WorkingDirectory = $WorkingDirectory }
    $Info.RedirectStandardInput = $true
    $Info.RedirectStandardOutput = $true
    $Info.RedirectStandardError = $true
    # Every PG* variable can redirect or change authentication; REDISCLI_AUTH and cloud credentials are secrets too.
    $NamesToRemove = @($Info.EnvironmentVariables.Keys | Where-Object {
        $Name = [string]$_
        ($Name -match '^(?i:PG)') -or ($Name -match '^(?i:STRATA_)') -or ($Name -match '^(?i:AWS_)') -or
        ($Name -match '^(?i:REDISCLI_)')
    })
    foreach ($Name in $NamesToRemove) {
        [void]$Info.EnvironmentVariables.Remove($Name)
    }
    foreach ($Name in $Environment.Keys) {
        $Info.EnvironmentVariables[$Name] = [string]$Environment[$Name]
    }
    $Process = New-Object System.Diagnostics.Process
    $Process.StartInfo = $Info
    if (-not $Process.Start()) {
        throw "Could not start $FilePath."
    }
    $OutTask = $Process.StandardOutput.ReadToEndAsync()
    $ErrTask = $Process.StandardError.ReadToEndAsync()
    if ($StandardInput -ne '') {
        $Bytes = [Text.Encoding]::UTF8.GetBytes($StandardInput)
        $Process.StandardInput.BaseStream.Write($Bytes, 0, $Bytes.Length)
        $Process.StandardInput.BaseStream.Flush()
    }
    $Process.StandardInput.Close()
    $Process.WaitForExit()
    return @{
        ExitCode = $Process.ExitCode
        Out = $OutTask.Result
        Err = $ErrTask.Result
    }
}

# Removes a secret from text before showing an error.
function Hide-Secret {
    param([string]$Text, [string]$Secret)
    if ([string]::IsNullOrEmpty($Text)) { return '' }
    if ([string]::IsNullOrEmpty($Secret)) { return $Text }
    return $Text.Replace($Secret, '[redacted]')
}

# Reads the [options] entries from a settings file.
function Read-ExistingConfig {
    param([string]$Path)
    $Values = @{}
    $InOptions = $false
    foreach ($Line in [IO.File]::ReadAllLines($Path)) {
        $Trimmed = $Line.Trim()
        if ($Trimmed -match '^\[(.+)\]$') {
            $InOptions = ($Matches[1].Trim() -ieq 'options')
            continue
        }
        if (-not $InOptions -or $Trimmed -eq '' -or $Trimmed.StartsWith('#') -or $Trimmed.StartsWith(';')) {
            continue
        }
        if ($Trimmed -match '^([^=:]+?)\s*[=:]\s*(.*)$') {
            $Name = $Matches[1].Trim().ToLowerInvariant()
            $Values[$Name] = $Matches[2].Trim()
        }
    }
    return $Values
}

# Gets a non-secret value from the existing configuration, or a fallback.
function Existing-Value {
    param([string]$Name, [string]$Fallback = '')
    if ($Script:Existing.ContainsKey($Name)) { return [string]$Script:Existing[$Name] }
    return $Fallback
}

# Whether an address is one of the loopback names or addresses.
function Test-LoopbackAddress {
    param([string]$Address)
    return ($Address -in @('127.0.0.1', 'localhost', '::1'))
}

# Returns the security identifier of the owner of a file or folder.
function Get-PathOwnerSid {
    param([string]$Path)
    $Acl = Get-Acl -LiteralPath $Path
    return $Acl.GetOwner([Security.Principal.SecurityIdentifier]).Value
}

# Whether a path has the reparse point attribute (symlink, junction or mount point).
function Test-ReparsePoint {
    param([string]$Path)
    $Attributes = [IO.File]::GetAttributes($Path)
    return (($Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0)
}

# Refuses any existing folder or file in a path that is a reparse point.
function Assert-NoReparseInPath {
    param([string]$FullPath, [string]$What)
    $Current = [IO.Path]::GetPathRoot($FullPath)
    $Parts = $FullPath.Substring($Current.Length).Split([char[]]@('\'), [StringSplitOptions]::RemoveEmptyEntries)
    foreach ($Part in $Parts) {
        $Current = Join-Path $Current $Part
        $Attributes = $null
        try {
            $Attributes = [IO.File]::GetAttributes($Current)
        } catch [IO.FileNotFoundException] {
            break
        } catch [IO.DirectoryNotFoundException] {
            break
        }
        if (($Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
            throw "$What cannot contain a reparse point: $Current"
        }
    }
}

# Counts the hard links of a file with Windows' own file system tool.
function Get-HardLinkCount {
    param([string]$Path)
    $Fsutil = Join-Path $env:SystemRoot 'System32\fsutil.exe'
    if (-not [IO.File]::Exists($Fsutil)) {
        throw "fsutil.exe was not found; cannot check hard links for $Path."
    }
    $Lines = @(& $Fsutil hardlink list $Path 2>$null)
    if ($LASTEXITCODE -ne 0) {
        throw "Could not count hard links for $Path."
    }
    return @($Lines | Where-Object { $_.Trim() -ne '' }).Count
}

# Refuses a file that has more than one hard link.
function Assert-SingleHardLink {
    param([string]$Path)
    $Count = Get-HardLinkCount $Path
    if ($Count -ne 1) {
        throw "Refusing file with $Count hard links: $Path"
    }
}

# Whether a folder exists, is owned by administrators, and no other principal may change it.
function Test-AdminOnlyDirectory {
    param([string]$Path)
    try {
        if (-not [IO.Directory]::Exists($Path)) { return $false }
        if (Test-ReparsePoint $Path) { return $false }
        $Owner = Get-PathOwnerSid $Path
        if ($Owner -notin @($Script:AdministratorsSid, $Script:SystemSid, $Script:TrustedInstallerSid)) { return $false }
        $Acl = Get-Acl -LiteralPath $Path
        $WriteMask = 0x000D0156
        # review: map generic rights to the specific rights they stand for, and judge every Allow rule, including inherit-only rules that later files inherit.
        $GenericWriteRight = 0x40000000
        $GenericAllRight = 0x10000000
        $WriteSpecificRights = 0x00120116
        $AllSpecificRights = 0x001F01FF
        foreach ($Rule in @($Acl.Access)) {
            if ($Rule.AccessControlType -ne [Security.AccessControl.AccessControlType]::Allow) { continue }
            $Rights = [int]$Rule.FileSystemRights
            if (($Rights -band $GenericAllRight) -ne 0) { $Rights = $Rights -bor $AllSpecificRights }
            if (($Rights -band $GenericWriteRight) -ne 0) { $Rights = $Rights -bor $WriteSpecificRights }
            if (($Rights -band $WriteMask) -eq 0) { continue }
            $RuleSid = ''
            try { $RuleSid = $Rule.IdentityReference.Translate([Security.Principal.SecurityIdentifier]).Value } catch { }
            if ($RuleSid -notin @($Script:AdministratorsSid, $Script:SystemSid, $Script:TrustedInstallerSid)) {
                return $false
            }
        }
        return $true
    } catch {
        return $false
    }
}

# Refuses a folder that is not administrators-only.
function Assert-AdminOnlyDirectory {
    param([string]$Path, [string]$What)
    if (-not (Test-AdminOnlyDirectory $Path)) {
        throw "$What must be an Administrators-only folder: $Path"
    }
}

# Refuses addons_path or client_dir unless it is inside the administrators-only program folder.
function Assert-AdminOnlyInsideProgram {
    param([string]$Path, [string]$What)
    if ([string]::IsNullOrWhiteSpace($Path)) { throw "$What is needed." }
    $Full = [IO.Path]::GetFullPath($Path).TrimEnd('\')
    $Root = [IO.Path]::GetFullPath($Script:ProgramDir).TrimEnd('\')
    if (-not $Full.StartsWith($Root + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw "$What must be a folder inside $Root so no user can change what Strata loads or serves: $Full"
    }
    Assert-NoReparseInPath $Full $What
    $Probe = $Full
    while (-not [IO.Directory]::Exists($Probe)) {
        $Parent = Split-Path -Parent $Probe
        if ([string]::IsNullOrEmpty($Parent) -or $Parent -eq $Probe) { break }
        $Probe = $Parent
    }
    Assert-AdminOnlyDirectory $Probe $What
}

# Checks one relative path from a release hash manifest.
function Assert-ManifestRelativePath {
    param([string]$Relative)
    if ([string]::IsNullOrEmpty($Relative) -or $Relative.StartsWith('/') -or
        $Relative.IndexOf('\') -ge 0 -or $Relative.EndsWith('/') -or $Relative -match '[\x00-\x1F\x7F]') {
        throw "Release hash list has an invalid relative path: $Relative"
    }
    foreach ($Segment in $Relative.Split('/')) {
        if ($Segment -eq '' -or $Segment -eq '.' -or $Segment -eq '..') {
            throw "Release hash list has an invalid relative path: $Relative"
        }
    }
}

# Computes the lower-case SHA-256 of a file, holding it open without sharing write.
function Get-FileSha256 {
    param([string]$Path)
    $Stream = [IO.File]::Open($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
    try {
        $Sha = [Security.Cryptography.SHA256]::Create()
        try { $Hash = $Sha.ComputeHash($Stream) } finally { $Sha.Dispose() }
        return ([BitConverter]::ToString($Hash).Replace('-', '').ToLowerInvariant())
    } finally {
        $Stream.Dispose()
    }
}

# Computes SHA-256 from a stream and leaves it at its start again.
function Get-StreamSha256 {
    param([IO.Stream]$Stream)
    $Stream.Position = 0
    $Sha = [Security.Cryptography.SHA256]::Create()
    try { $Hash = $Sha.ComputeHash($Stream) } finally { $Sha.Dispose() }
    $Stream.Position = 0
    return ([BitConverter]::ToString($Hash).Replace('-', '').ToLowerInvariant())
}

# Lists every entry below a release without following reparse points; optionally checks ownership and hard links.
function Get-ReleaseEntries {
    param([string]$Root, [string]$What, [bool]$CheckOwnership)
    $Entries = New-Object 'System.Collections.Generic.List[object]'
    $Stack = New-Object 'System.Collections.Generic.Stack[string]'
    $Stack.Push($Root)
    while ($Stack.Count -gt 0) {
        $Folder = $Stack.Pop()
        foreach ($Entry in [IO.Directory]::GetFileSystemEntries($Folder)) {
            $Attributes = [IO.File]::GetAttributes($Entry)
            if (($Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
                throw "$What cannot contain a reparse point: $Entry"
            }
            $IsDirectory = (($Attributes -band [IO.FileAttributes]::Directory) -ne 0)
            if ($CheckOwnership) {
                if ((Get-PathOwnerSid $Entry) -ne $Script:AdministratorsSid) {
                    throw "$What entries must be owned by Administrators: $Entry"
                }
            }
            if (-not $IsDirectory) { Assert-SingleHardLink $Entry }
            $Relative = $Entry.Substring($Root.Length).TrimStart([char]'\').Replace('\', '/')
            $Entries.Add(@{ FullName = $Entry; Relative = $Relative; IsDirectory = $IsDirectory })
            if ($IsDirectory) { $Stack.Push($Entry) }
        }
    }
    return $Entries
}

# Removes an installer-made program copy after checking it is an Administrators-owned real folder with no links.
function Remove-ProgramCopy {
    param([string]$Path)
    if (-not [IO.Directory]::Exists($Path)) { return }
    if (Test-ReparsePoint $Path) { throw "Refusing to remove a program folder that is a reparse point: $Path" }
    if ((Get-PathOwnerSid $Path) -ne $Script:AdministratorsSid) { throw "Refusing to remove a program folder not owned by Administrators: $Path" }
    [void](Get-ReleaseEntries -Root $Path -What 'Old program folder' -CheckOwnership $true)
    Remove-Item -LiteralPath $Path -Recurse -Force
}

# Checks the release layout, ownership, hashes and required runtime DLLs, and returns where its built client lives.
function Get-ReleaseLayout {
    param([string]$Path)
    if ([string]::IsNullOrWhiteSpace($Path)) { throw 'Name the built release folder.' }
    $Full = [IO.Path]::GetFullPath($Path)
    if (-not [IO.Directory]::Exists($Full)) { throw "Release folder not found: $Full" }
    if (Test-ReparsePoint $Full) { throw "Release folder cannot be a reparse point: $Full" }
    $CheckOwnership = -not $Script:DryRun
    if ($CheckOwnership) {
        if ((Get-PathOwnerSid $Full) -ne $Script:AdministratorsSid) {
            throw "Release folder must be owned by Administrators: $Full"
        }
    }
    $Exe = Join-Path $Full 'strata.exe'
    if (-not [IO.File]::Exists($Exe)) { throw "Release has no strata.exe: $Full" }
    if (-not [IO.Directory]::Exists((Join-Path $Full 'apps'))) { throw "Release has no apps folder: $Full" }
    $ClientDir = Join-Path $Full 'client'
    if (-not [IO.Directory]::Exists($ClientDir)) { throw "Release has no client folder: $Full" }
    $Entries = @(Get-ReleaseEntries -Root $Full -What 'Release folder' -CheckOwnership $CheckOwnership)
    $CopyEntries = New-Object 'System.Collections.Generic.List[object]'
    $CopyMap = @{}
    foreach ($Entry in $Entries) {
        if ($Entry.IsDirectory) { continue }
        $Relative = [string]$Entry.Relative
        $IsTopLevel = ($Relative.IndexOf('/') -lt 0)
        $IsRuntime = ($IsTopLevel -and $Relative -match '^(?i:.*\.dll)$')
        $IsAppOrClient = ($Relative -match '^(?i:apps|client)/')
        if (($Relative -ieq 'strata.exe') -or $IsRuntime -or $IsAppOrClient) {
            $CopyEntries.Add($Entry)
            $CopyMap[$Relative.ToLowerInvariant()] = $Entry
        }
    }
    if (-not $CopyMap.ContainsKey('strata.exe')) { throw "Release has no strata.exe: $Full" }
    $TopDlls = @($CopyEntries | Where-Object { ([string]$_.Relative).IndexOf('/') -lt 0 -and ([string]$_.Relative) -match '(?i)\.dll$' } |
        ForEach-Object { ([string]$_.Relative).ToLowerInvariant() })
    if ('libpq.dll' -notin $TopDlls) { throw "Release has no libpq.dll beside strata.exe: $Full" }
    if (@($TopDlls | Where-Object { $_ -match '^libssl.*\.dll$' }).Count -eq 0) {
        throw "Release has no libssl DLL beside strata.exe: $Full"
    }
    if (@($TopDlls | Where-Object { $_ -match '^libcrypto.*\.dll$' }).Count -eq 0) {
        throw "Release has no libcrypto DLL beside strata.exe: $Full"
    }
    $Relative = ''
    if ($CopyMap.ContainsKey('client/dist/index.html')) {
        $Relative = 'client\dist'
    } elseif ($CopyMap.ContainsKey('client/index.html')) {
        $Relative = 'client'
    } else {
        throw "Release client folder has neither client\dist\index.html nor client\index.html: $Full"
    }
    $ManifestName = 'strata.sha256'
    $ManifestEntry = @($Entries | Where-Object { (-not $_.IsDirectory) -and ([string]$_.Relative -ieq $ManifestName) })
    if ($ManifestEntry.Count -ne 1) {
        throw "Release has no $ManifestName list of SHA-256 hashes: $Full"
    }
    $ManifestPath = Join-Path $Full $ManifestName
    $Declared = @{}
    foreach ($Line in [IO.File]::ReadAllLines($ManifestPath)) {
        if ($Line.Trim() -eq '') { continue }
        if ($Line -notmatch '^([0-9A-Fa-f]{64}) [ *](.+)$') {
            throw "Each line of $ManifestPath must be '<64 hexadecimal digits>  <relative path>'."
        }
        $Hash = $Matches[1].ToLowerInvariant()
        $Listed = $Matches[2]
        while ($Listed.StartsWith('./')) { $Listed = $Listed.Substring(2) }
        Assert-ManifestRelativePath $Listed
        $Key = $Listed.ToLowerInvariant()
        if ($Declared.ContainsKey($Key)) { throw "Release hash list names $Listed twice." }
        if ($Key -eq $ManifestName) { throw 'The release hash list must not list itself.' }
        $Declared[$Key] = $Hash
    }
    foreach ($Key in $CopyMap.Keys) {
        if (-not $Declared.ContainsKey($Key)) {
            throw "Release hash list $ManifestPath does not list $Key."
        }
    }
    foreach ($Key in $Declared.Keys) {
        if (-not $CopyMap.ContainsKey($Key)) {
            throw "Release hash list $ManifestPath lists $Key, which is not copied from the release."
        }
    }
    foreach ($Entry in $CopyEntries) {
        $Key = ([string]$Entry.Relative).ToLowerInvariant()
        $Actual = Get-FileSha256 -Path ([string]$Entry.FullName)
        if ($Actual -cne $Declared[$Key]) {
            throw "Release file $($Entry.Relative) does not match its SHA-256 in $ManifestPath."
        }
    }
    return @{
        Root = $Full
        Code = $Full
        Exe = $Exe
        ClientRelative = $Relative
        ManifestPath = $ManifestPath
        Hashes = $Declared
        Files = @($CopyEntries.ToArray())
    }
}

# Makes a sort key that orders PostgreSQL version folders by number, not by their digits.
function Get-PostgresVersionSortKey {
    param([string]$Name)
    if ($Name -notmatch '^\d+(\.\d+)*$') { return '' }
    return (@($Name.Split('.') | ForEach-Object { $_.PadLeft(6, '0') }) -join '.')
}

# Finds psql in an administrators-only folder, preferring the default PostgreSQL folders.
function Find-Psql {
    if ($env:ProgramFiles) {
        $Root = Join-Path $env:ProgramFiles 'PostgreSQL'
        if ([IO.Directory]::Exists($Root) -and (Test-AdminOnlyDirectory $Root)) {
            $Dirs = @([IO.Directory]::GetDirectories($Root) | ForEach-Object {
                @{ Path = $_; Key = (Get-PostgresVersionSortKey (Split-Path -Leaf $_)) }
            } | Where-Object { $_.Key -ne '' } | Sort-Object Key -Descending)
            foreach ($Dir in $Dirs) {
                $Candidate = Join-Path $Dir.Path 'bin\psql.exe'
                if ([IO.File]::Exists($Candidate) -and (Test-AdminOnlyDirectory (Split-Path -Parent $Candidate))) {
                    return $Candidate
                }
            }
        }
    }
    foreach ($Directory in @($env:PATH -split ';')) {
        $Trimmed = $Directory.Trim().Trim('"')
        if ($Trimmed -eq '' -or -not [IO.Path]::IsPathRooted($Trimmed)) { continue }
        if (-not (Test-AdminOnlyDirectory $Trimmed)) { continue }
        $Candidate = Join-Path $Trimmed 'psql.exe'
        if ([IO.File]::Exists($Candidate)) { return $Candidate }
    }
    return ''
}

# Runs psql with a password in the child's environment, never on its command line.
function Invoke-Psql {
    param(
        [string]$Psql,
        [string]$HostName,
        [int]$Port,
        [string]$User,
        [string]$Database,
        [string]$Sql,
        [string]$Password = '',
        [string]$SslMode = ''
    )
    if ($SslMode -eq '') { throw 'A PostgreSQL SSL mode is needed for every psql connection.' }
    $Args = @('-X', '-w', '-q', '-t', '-A', '-v', 'ON_ERROR_STOP=1',
        '-h', $HostName, '-p', [string]$Port, '-U', $User, '-d', $Database)
    # review: psql receives the database password through PGPASSWORD in this child's environment; it is never on the command line.
    $Env = @{ PGCONNECT_TIMEOUT = '10'; PGSSLMODE = $SslMode }
    if ($Password -ne '') { $Env['PGPASSWORD'] = $Password }
    $Result = Invoke-CapturedProcess -FilePath $Psql -Arguments $Args -StandardInput ($Sql + "`n") -Environment $Env
    $Result.Out = Hide-Secret $Result.Out $Password
    $Result.Err = Hide-Secret $Result.Err $Password
    return $Result
}

# Quotes a SQL string literal by doubling its single quotes.
function ConvertTo-SqlLiteral {
    param([string]$Value)
    return ("'" + $Value.Replace("'", "''") + "'")
}

# Quotes a checked SQL identifier with double quotes.
function ConvertTo-SqlIdentifier {
    param([string]$Value)
    return ('"' + $Value.Replace('"', '""') + '"')
}

# Checks a database identifier and refuses PostgreSQL's reserved pg_ prefix.
function Assert-DatabaseName {
    param([string]$Name, [string]$What)
    if ($Name -notmatch '^[a-z_][a-z0-9_]{0,62}$') {
        throw "$What has to be a lower-case PostgreSQL name: letters, digits and underscores, at most 63 characters."
    }
    if ($Name -match '^pg_') {
        throw "$What cannot start with pg_: PostgreSQL reserves that prefix."
    }
}

# Checks a Redis address before writing it: redis:// only for this computer, database 0 to 15, no credentials.
function Assert-RedisUrl {
    param([string]$Url)
    if ($Url -eq '') { throw 'A Redis address is needed when the servers share a Redis.' }
    if ($Url -match '^rediss?://[^/?#]*@') {
        throw 'Redis address must not contain a user name or password; use redis_user and redis_password instead.'
    }
    if ($Url -notmatch '^(redis|rediss)://([^/?#]+)(/[^/?#]*)?$') {
        throw 'Redis address must look like redis://host[:port][/database] or rediss://host[:port][/database], with no user name or password in it.'
    }
    $Scheme = $Matches[1]
    $Authority = $Matches[2]
    $Path = ''
    if ($Matches.ContainsKey(3)) { $Path = $Matches[3] }
    $HostName = ''
    $PortText = ''
    if ($Authority -match '^\[([0-9A-Fa-f:.]+)\](?::([0-9]+))?$') {
        $Inner = $Matches[1]
        if ($Inner -notmatch ':') { throw 'Redis address brackets must hold an IPv6 address.' }
        $HostName = '[' + $Inner + ']'
        if ($Matches.ContainsKey(2)) { $PortText = $Matches[2] }
    } else {
        $HostOnly = $Authority
        if ($Authority -match ':') {
            if ($Authority -notmatch '^([^:]+):([0-9]+)$') { throw 'Redis address host and port must look like host:port.' }
            $HostOnly = $Matches[1]
            $PortText = $Matches[2]
        }
        foreach ($Label in $HostOnly.Split('.')) {
            if ($Label -notmatch '^[A-Za-z0-9](?:[A-Za-z0-9-]*[A-Za-z0-9])?$') {
                throw 'Redis address host must be a host name, an IPv4 address or a bracketed IPv6 address.'
            }
        }
        $HostName = $HostOnly
    }
    if ($PortText -ne '') {
        $Port = 0
        if ($PortText.Length -gt 5 -or -not [int]::TryParse($PortText, [ref]$Port) -or $Port -lt 1 -or $Port -gt 65535) {
            throw 'Redis address port must be a whole number from 1 to 65535.'
        }
    }
    if ($Path -ne '') {
        $DatabaseText = $Path.Substring(1)
        $Database = 0
        if ($DatabaseText -notmatch '^(0|[1-9][0-9]?)$' -or -not [int]::TryParse($DatabaseText, [ref]$Database) -or $Database -gt 15) {
            throw 'Redis address database must be a whole number from 0 to 15.'
        }
    }
    if ($Scheme -eq 'redis') {
        $Loopback = @('localhost', '127.0.0.1', '[::1]')
        if ($Loopback -notcontains $HostName.ToLowerInvariant()) {
            throw ("redis:// is only allowed for this computer (localhost, 127.0.0.1 or [::1]); use rediss:// for another computer such as {0}." -f $HostName)
        }
    }
}

# Refuses a data, files or secrets folder that would weaken the configuration folder.
function Assert-SafeStateFolder {
    param([string]$Path, [string]$What)
    # review: first version allows state folders only inside the installer-owned state root; loosening this needs a dedicated-path ownership check.
    if ([string]::IsNullOrWhiteSpace($Path)) { return }
    $Full = [IO.Path]::GetFullPath($Path).TrimEnd('\')
    $Root = [IO.Path]::GetFullPath($Script:StateRoot).TrimEnd('\')
    if (-not $Full.StartsWith($Root + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw "$What must be a dedicated folder inside $Root in this first version."
    }
    $CheckPath = $Root
    if ([IO.Directory]::Exists($CheckPath) -and (([IO.File]::GetAttributes($CheckPath) -band [IO.FileAttributes]::ReparsePoint) -ne 0)) {
        throw "The Strata state folder cannot be a reparse point: $CheckPath"
    }
    foreach ($Segment in $Full.Substring($Root.Length + 1).Split('\')) {
        $CheckPath = Join-Path $CheckPath $Segment
        if ([IO.Directory]::Exists($CheckPath) -and (([IO.File]::GetAttributes($CheckPath) -band [IO.FileAttributes]::ReparsePoint) -ne 0)) {
            throw "$What cannot contain a reparse point: $CheckPath"
        }
    }
}

# Refuses overlapping data, files and secrets folders.
function Assert-DistinctStateFolders {
    param([string]$DataDir, [string]$FilesDir, [string]$SecretsDir)
    $SecretsFull = [IO.Path]::GetFullPath($SecretsDir).TrimEnd('\')
    $DataFull = [IO.Path]::GetFullPath($DataDir).TrimEnd('\')
    if ($SecretsFull -ieq $DataFull -or $SecretsFull.StartsWith($DataFull + '\', [StringComparison]::OrdinalIgnoreCase) -or
        $DataFull.StartsWith($SecretsFull + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw 'secrets_dir must be separate from data_dir and neither may contain the other.'
    }
    if ($FilesDir -ne '') {
        $FilesFull = [IO.Path]::GetFullPath($FilesDir).TrimEnd('\')
        if ($SecretsFull -ieq $FilesFull -or $SecretsFull.StartsWith($FilesFull + '\', [StringComparison]::OrdinalIgnoreCase) -or
            $FilesFull.StartsWith($SecretsFull + '\', [StringComparison]::OrdinalIgnoreCase)) {
            throw 'secrets_dir must be separate from files_dir and neither may contain the other.'
        }
    }
}

# Chooses the default SSL mode from the connection host and an existing answer.
function Get-DefaultSslMode {
    param([string]$HostName, [string]$Existing = '', [string]$PreviousHost = '')
    if ($Existing -in @('disable', 'allow', 'prefer', 'require', 'verify-ca', 'verify-full') -and
        ($PreviousHost -eq '' -or $PreviousHost -ieq $HostName)) { return $Existing }
    if (Test-LoopbackAddress $HostName) { return 'prefer' }
    return 'verify-full'
}

# Reads a true/false setting from the existing file.
function Read-ExistingBool {
    param([string]$Name, [bool]$Fallback)
    $Text = Existing-Value $Name ''
    if ($Text -eq '') { return $Fallback }
    return (-not ($Text -match '^(?i:false|no|off|0)$'))
}

# Converts a PowerShell boolean to the spelling Strata's settings file accepts.
function ConvertTo-ConfigBool {
    param([bool]$Value)
    if ($Value) { return 'True' }
    return 'False'
}

# Returns the SID of the named local account when it exists.
function Get-LocalAccountSid {
    param([string]$Name)
    try {
        $Account = Get-LocalUser -Name $Name -ErrorAction Stop
        if ($Account) { return $Account.SID.Value }
    } catch {
        return ''
    }
    return ''
}

# Owners accepted for entries in the installer's state folder.
function Get-StateTrustedOwnerSids {
    $Trusted = @($Script:AdministratorsSid, $Script:SystemSid)
    $ServiceSid = Get-LocalAccountSid $Script:ServiceAccountName
    if ($ServiceSid -ne '') { $Trusted += $ServiceSid }
    return $Trusted
}

# Refuses a state folder, reparse point, hard link or entry that an untrusted principal owns.
function Assert-StateRootTrusted {
    if (-not [IO.Directory]::Exists($Script:StateRoot)) { return }
    if (Test-ReparsePoint $Script:StateRoot) {
        throw "The Strata state folder cannot be a reparse point: $($Script:StateRoot)"
    }
    $RootOwner = Get-PathOwnerSid $Script:StateRoot
    if ($RootOwner -notin @($Script:AdministratorsSid, $Script:SystemSid)) {
        throw "The Strata state folder must be owned by Administrators or SYSTEM: $($Script:StateRoot)"
    }
    $Trusted = @(Get-StateTrustedOwnerSids)
    $Stack = New-Object 'System.Collections.Generic.Stack[string]'
    $Stack.Push($Script:StateRoot)
    while ($Stack.Count -gt 0) {
        $Folder = $Stack.Pop()
        foreach ($Entry in [IO.Directory]::GetFileSystemEntries($Folder)) {
            $Attributes = [IO.File]::GetAttributes($Entry)
            if (($Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
                throw "The Strata state folder cannot contain a reparse point: $Entry"
            }
            $Owner = Get-PathOwnerSid $Entry
            if ($Owner -notin $Trusted) {
                throw "The Strata state folder contains an entry owned by an untrusted account: $Entry"
            }
            if (($Attributes -band [IO.FileAttributes]::Directory) -ne 0) {
                $Stack.Push($Entry)
            } else {
                Assert-SingleHardLink $Entry
            }
        }
    }
}

# Whether the state folder has the marker this installer writes after taking ownership.
function Test-StateMarker {
    $Marker = Join-Path $Script:StateRoot $Script:StateMarkerName
    if (-not [IO.File]::Exists($Marker)) { return $false }
    if (Test-ReparsePoint $Marker) { throw "The installer state marker cannot be a reparse point: $Marker" }
    if ((Get-PathOwnerSid $Marker) -ne $Script:AdministratorsSid) {
        throw "The installer state marker must be owned by Administrators: $Marker"
    }
    Assert-SingleHardLink $Marker
    return $true
}

# Writes the installer's ownership marker into a state folder already protected by administrators.
function Initialize-StateMarker {
    $Marker = Join-Path $Script:StateRoot $Script:StateMarkerName
    if ([IO.File]::Exists($Marker) -or [IO.Directory]::Exists($Marker)) {
        if (-not [IO.File]::Exists($Marker)) { throw "The installer state marker is not a file: $Marker" }
        [void](Test-StateMarker)
        return
    }
    $Stream = [IO.File]::Open($Marker, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
    $Stream.Dispose()
    Set-ExplicitAccessList -Path $Marker -IsDirectory $false -Level 'read' -ServiceSid '' -GrantSystem $true
    Add-Change ("Marked the state folder as created by this installer: {0}" -f $Marker)
}

# Checks that the shell is elevated before making changes.
function Assert-Administrator {
    $Identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $Principal = New-Object Security.Principal.WindowsPrincipal($Identity)
    if (-not $Principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Run this installer from an elevated Windows PowerShell window.'
    }
}

# Detects whether Strata, its configuration or its service is already present.
function Find-ExistingInstallation {
    if ([IO.File]::Exists($Script:StateRoot)) {
        throw "The Strata state path is a file, not a folder: $($Script:StateRoot)"
    }
    $Script:ExistingConfig = [IO.File]::Exists($Script:ConfigPath)
    $Script:ExistingProgram = [IO.Directory]::Exists($Script:ProgramDir)
    $Script:ExistingService = $false
    try {
        $Task = Get-ScheduledTask -TaskName $Script:TaskName -ErrorAction SilentlyContinue
        if ($Task) {
            $Script:ExistingService = $true
            $Script:ServiceWasRunning = ($Task.State -eq 'Running')
        }
    } catch {
        $Script:ExistingService = $false
    }
    if (-not $Script:DryRun -and [IO.Directory]::Exists($Script:StateRoot)) {
        Assert-StateRootTrusted
        $HasMarker = Test-StateMarker
        if (-not ($Script:ExistingConfig -or $Script:ExistingProgram -or $Script:ExistingService) -and -not $HasMarker) {
            throw "The state folder $($Script:StateRoot) already exists but was not made by this installer. Move it aside before a first install."
        }
    }
    if ($Script:ExistingConfig) {
        if (-not $Script:DryRun) {
            $Script:Existing = Read-ExistingConfig $Script:ConfigPath
            $Script:ExistingAdminHash = Existing-Value 'admin_passwd'
        }
    }
}

# Prints the plan for -WhatIf without prompting, downloading or changing anything.
function Show-DryRunPlan {
    Write-Host 'Strata installer for Windows - DRY RUN (no changes will be made)'
    Find-ExistingInstallation
    if ($Script:ExistingConfig -or $Script:ExistingProgram -or $Script:ExistingService) {
        Write-Host 'Existing installation: found; this run would offer update answers.'
    } else {
        Write-Host 'Existing installation: not found; this run would ask first-install questions.'
    }
    Write-Host ''
    Write-Host '1. PostgreSQL (optional):'
    Write-Host '   Would ask whether to install a local server or use an existing one.'
    Write-Host '   Windows local install would accept an official EDB installer URL or local file,'
    Write-Host '   require its pinned SHA-256 and exact valid signer, download it into a new'
    Write-Host '   Administrators-only folder, following at most 5 manual HTTPS redirects on official'
    Write-Host '   hosts, hold it open without write sharing through checks and start, install with a'
    Write-Host '   throwaway superuser password, then set the real one through a local SCRAM-SHA-256'
    Write-Host '   verifier on stdin.'
    Write-Host '   It would set listen_addresses=localhost, require loopback-only pg_hba.conf,'
    Write-Host '   report matching firewall rules, and create role strata with LOGIN, CREATEDB'
    Write-Host '   only when dbfilter or list_db needs it, never a superuser, and for one'
    Write-Host '   database a database owned by that role with PUBLIC access revoked.'
    Write-Host ''
    Write-Host '2. Redis (optional):'
    Write-Host '   Would ask whether to set up or change shared Redis settings, then whether'
    Write-Host '   the servers share a Redis. If yes, would ask for redis_url, redis_user,'
    Write-Host '   redis_password (hidden) and redis_ca_file, checking that redis:// is only'
    Write-Host '   used for this computer and that the database is 0 to 15.'
    Write-Host '   The four settings would be written only when Redis is shared; otherwise'
    Write-Host '   they would be left out or removed. Redis has no official Windows build;'
    Write-Host '   nothing would be downloaded or installed for Redis (Memurai is separate).'
    Write-Host ''
    Write-Host '3. Strata program:'
    if ($ReleaseDir -ne '') {
        $Layout = Get-ReleaseLayout $ReleaseDir
        Write-Host ("   Release checked: {0} (layout valid)" -f (Split-Path -Leaf $Layout.Root))
    Write-Host ("   Would require an Administrators-owned release with no reparse points or hard links,")
    Write-Host ("   pinned hashes in strata.sha256, and libpq, libssl and libcrypto DLLs beside strata.exe;")
    Write-Host ("   then copy its listed strata.exe, runtime DLLs, apps\ and client\ to {0}" -f $Script:ProgramDir)
        Write-Host ("   Client folder in configuration would be {0}" -f (Join-Path $Script:ProgramDir $Layout.ClientRelative))
    } else {
        Write-Host ("   Would ask for a built release folder and copy it to {0}" -f $Script:ProgramDir)
    }
    Write-Host ("   On update, the old copy would be kept beside it as {0}.previous" -f $Script:ProgramDir)
    Write-Host "   until the new service starts successfully."
    Write-Host ''
    Write-Host '4. Configuration:'
    Write-Host ("   Would ask each value with a default and write {0}" -f $Script:ConfigPath)
    Write-Host '   readable only by Administrators and the service account.'
    Write-Host '   addons_path and client_dir must be inside the Administrators-only program folder.'
    Write-Host '   Secrets would be read hidden and never printed. The master password would'
    Write-Host '   be sealed by: strata.exe master-password -c <temporary configuration>'
    Write-Host '   Database passwords must be printable ASCII without spaces (0x21 to 0x7E).'
    Write-Host '   Settings written: db_host, db_port, db_user, db_password, db_sslmode,'
    Write-Host '   db_name, dbfilter, list_db, http_interface, http_port, https, certificate,'
    Write-Host '   certificate_key, acme_directory, acme_names, acme_email, acme_agree_terms,'
    Write-Host '   data_dir, files_dir, secrets_dir, addons_path, client_dir, admin_passwd,'
    Write-Host '   limit_time_real, limit_memory_mb, max_cron_threads, sentry_dsn, monitor_url,'
    Write-Host '   monitor_key, monitor_name; redis_url, redis_user, redis_password and'
    Write-Host '   redis_ca_file only when the servers share a Redis.'
    Write-Host ''
    Write-Host '5. Service:'
    Write-Host ("   Would create low-rights local account {0} and scheduled task '{1}'," -f $Script:ServiceAccountName, $Script:TaskName)
    Write-Host '   triggered at startup, running: strata.exe serve -c <configuration>'
    Write-Host '   strata.exe has no Windows Service Control Manager entry point, so a scheduled'
    Write-Host '   task is used instead of an unsupported service or a third-party wrapper.'
    Write-Host ("   Program files: {0}; state and data: {1}" -f $Script:ProgramDir, $Script:StateRoot)
    Write-Host ''
    Write-Host '6. Update:'
    Write-Host '   On an existing installation, would offer changed answers, take a pg_dump -Fc'
    Write-Host '   backup into an Administrators-only backups folder and print its path, stop the task,'
    Write-Host '   replace the program, update the configuration, optionally run the upgrade as'
    Write-Host '   StrataSvc through a temporary scheduled-task action, then restart the task.'
    Write-Host '   If the new version fails after a migration may have run, the old version is not'
    Write-Host '   started over the database; the administrator is told where the backup is.'
    Write-Host ''
    Write-Host 'Dry run finished. No files, accounts, tasks, packages or downloads were changed.'
}

Assert-ScramSelfCheck
if ($Script:DryRun) {
    Show-DryRunPlan
    exit 0
}

# Reads database connection and database-selection answers into the plan.
function Read-DatabaseAnswers {
    param([switch]$WithProvisioning, [switch]$UsePlanConnection)
    $DefaultHost = Existing-Value 'db_host' 'localhost'
    $DefaultPort = 5432
    $PortText = Existing-Value 'db_port' '5432'
    $ParsedPort = 0
    if ([int]::TryParse($PortText, [ref]$ParsedPort) -and $ParsedPort -ge 1 -and $ParsedPort -le 65535) { $DefaultPort = $ParsedPort }
    $DefaultUser = Existing-Value 'db_user' 'strata'
    $DefaultFilter = Existing-Value 'dbfilter' ''
    $DefaultMany = ($DefaultFilter -ne '')
    $DefaultName = Existing-Value 'db_name' 'strata'
    if ($DefaultName -eq '') { $DefaultName = 'strata' }
    $DefaultListBool = Read-ExistingBool 'list_db' $true

    if ($UsePlanConnection) {
        $HostName = [string]$Script:Plan['DbHost']
        $Port = [int]$Script:Plan['DbPort']
    } else {
        $HostName = Read-TextValue 'PostgreSQL host' $DefaultHost
        $Port = Read-WholeNumber 'PostgreSQL port' $DefaultPort 1 65535
    }
    $User = Read-TextValue 'PostgreSQL user for Strata' $DefaultUser
    Assert-DatabaseName $User 'The Strata PostgreSQL user'
    $DefaultSsl = Get-DefaultSslMode $HostName (Existing-Value 'db_sslmode' '') $DefaultHost
    $CurrentPassword = Existing-Value 'db_password'
    if ($WithProvisioning) {
        $Password = Read-SecretValue 'PostgreSQL password for Strata' $CurrentPassword 12 -PrintableOnly
    } else {
        $Password = Read-SecretValue 'PostgreSQL password for Strata' $CurrentPassword 1 -PrintableOnly
    }
    $SslMode = Read-Choice 'PostgreSQL SSL mode' @('disable', 'allow', 'prefer', 'require', 'verify-ca', 'verify-full') $DefaultSsl
    $Script:Plan['DbHost'] = $HostName
    $Script:Plan['DbPort'] = $Port
    $Script:Plan['DbUser'] = $User
    $Script:Plan['DbPassword'] = $Password
    $Script:Plan['DbSslMode'] = $SslMode
    Read-DatabaseSelection -DefaultName $DefaultName -DefaultMany $DefaultMany -DefaultList $DefaultListBool -DefaultFilter $DefaultFilter
}

# Reads whether to serve one named database or many with dbfilter.
function Read-DatabaseSelection {
    param([string]$DefaultName, [bool]$DefaultMany, [bool]$DefaultList, [string]$DefaultFilter = '')
    if ($DefaultFilter -eq '') { $DefaultFilter = '%d' }
    $Many = Read-YesNo 'Serve many databases with dbfilter instead of one db_name?' $DefaultMany
    if ($Many) {
        $Filter = Read-TextValue 'dbfilter (%d is database name from host)' $DefaultFilter '%d'
        if ($Filter -eq '' -or $Filter -match '[\r\n]' -or $Filter.Length -gt 256) {
            throw 'dbfilter must be one nonempty line of at most 256 characters.'
        }
        $Script:Plan['DbFilter'] = $Filter
        $Script:Plan['DbName'] = ''
        $Script:Plan['ListDb'] = Read-YesNo 'Keep the database manager (list_db)?' $DefaultList
    } else {
        $Name = Read-TextValue 'Database name (db_name)' $DefaultName
        Assert-DatabaseName $Name 'db_name'
        $Script:Plan['DbName'] = $Name
        $Script:Plan['DbFilter'] = ''
        $Script:Plan['ListDb'] = Read-YesNo 'Enable the database manager (list_db)?' $DefaultList
    }
}

# Reads PostgreSQL administrator credentials needed to make the role and database.
function Read-PostgresAdministrator {
    param([string]$HostName, [int]$Port)
    $AdminUser = Read-TextValue 'PostgreSQL administrator user' 'postgres'
    $AdminPassword = Read-NewSecret 'PostgreSQL administrator password (hidden)' 1 -PrintableOnly
    $Script:Plan['PgAdminUser'] = $AdminUser
    $Script:Plan['PgAdminPassword'] = $AdminPassword
}

# Asks the PostgreSQL questions for a first install or an update.
function Read-PostgresStep {
    $Install = Read-YesNo 'Install a new local PostgreSQL server (official EDB installer on Windows)?' $false
    $Script:Plan['PgInstall'] = $Install
    if ($Install) {
        $Url = Read-TextValue 'Official EDB PostgreSQL installer HTTPS URL (or full path to a downloaded official installer)' ''
        if ($Url -eq '') { throw 'An installer URL or local official installer path is needed.' }
        $AdminPassword = Read-NewSecret 'PostgreSQL superuser password (hidden, at least 12 characters)' 12 -PrintableOnly
        $Port = Read-WholeNumber 'PostgreSQL port' 5432 1 65535
        $Script:Plan['PgInstallerSource'] = $Url
        $Script:Plan['PgAdminUser'] = 'postgres'
        $Script:Plan['PgAdminPassword'] = $AdminPassword
        $Script:Plan['DbHost'] = 'localhost'
        $Script:Plan['DbPort'] = $Port
        $Script:Plan['DbUser'] = Read-TextValue 'PostgreSQL user for Strata' (Existing-Value 'db_user' 'strata')
        Assert-DatabaseName $Script:Plan['DbUser'] 'The Strata PostgreSQL user'
        $Script:Plan['DbPassword'] = Read-SecretValue 'PostgreSQL password for Strata' (Existing-Value 'db_password') 12 -PrintableOnly
        $LocalSsl = Get-DefaultSslMode 'localhost' (Existing-Value 'db_sslmode' '') (Existing-Value 'db_host' 'localhost')
        $Script:Plan['DbSslMode'] = Read-Choice 'PostgreSQL SSL mode' @('disable', 'allow', 'prefer', 'require', 'verify-ca', 'verify-full') $LocalSsl
        $DefaultName = Existing-Value 'db_name' 'strata'
        if ($DefaultName -eq '') { $DefaultName = 'strata' }
        Read-DatabaseSelection -DefaultName $DefaultName -DefaultMany ((Existing-Value 'dbfilter') -ne '') -DefaultList (Read-ExistingBool 'list_db' $true) -DefaultFilter (Existing-Value 'dbfilter' '%d')
        return
    }

    $DefaultHost = Existing-Value 'db_host' 'localhost'
    $DefaultPortText = Existing-Value 'db_port' '5432'
    $DefaultPort = 0
    if (-not ([int]::TryParse($DefaultPortText, [ref]$DefaultPort) -and $DefaultPort -ge 1 -and $DefaultPort -le 65535)) { $DefaultPort = 5432 }
    $HostName = Read-TextValue 'Existing PostgreSQL host' $DefaultHost
    $Port = Read-WholeNumber 'Existing PostgreSQL port' $DefaultPort 1 65535
    $Script:Plan['DbHost'] = $HostName
    $Script:Plan['DbPort'] = $Port
    Read-PostgresAdministrator $HostName $Port
    Read-DatabaseAnswers -WithProvisioning -UsePlanConnection
}

# Asks whether the servers share a Redis and, if so, its address, user, password and CA file.
function Read-RedisStep {
    Write-Host ''
    Write-Host 'Redis is optional. Several Strata servers of one installation can share one Redis for changes and shared counts.'
    Write-Host 'Redis has no official Windows build. Memurai is a separately installed commercial server;'
    Write-Host 'this installer does not download Memurai or any Redis binary. Install one from its vendor'
    Write-Host 'if wanted, or use an existing Redis or Memurai server.'
    $CurrentUrl = Existing-Value 'redis_url' ''
    $Share = Read-YesNo 'Do the servers share a Redis?' ($CurrentUrl -ne '')
    if (-not $Share) {
        $Script:Plan['RedisUrl'] = ''
        $Script:Plan['RedisUser'] = ''
        $Script:Plan['RedisPassword'] = ''
        $Script:Plan['RedisCaFile'] = ''
        return
    }
    $Url = Read-TextValue 'Redis address (redis:// only to this computer; rediss:// to another; database 0 to 15)' $CurrentUrl
    Assert-RedisUrl $Url
    $User = Read-TextValue 'Redis ACL user name (may be blank)' (Existing-Value 'redis_user' '') -AllowEmpty -Clearable
    $Password = Read-SecretValue 'Redis password (hidden)' (Existing-Value 'redis_password' '') 1 -AllowClear
    $CaFile = Read-TextValue 'Redis CA certificate PEM file (full path; blank uses the system CAs)' (Existing-Value 'redis_ca_file' '') -AllowEmpty -Clearable -AbsolutePath
    if ($CaFile -ne '' -and -not [IO.File]::Exists($CaFile)) { throw "Redis CA file not found: $CaFile" }
    $Script:Plan['RedisUrl'] = $Url
    $Script:Plan['RedisUser'] = $User
    $Script:Plan['RedisPassword'] = $Password
    $Script:Plan['RedisCaFile'] = $CaFile
}

# Asks the remaining configuration answers and builds the values for strata.conf.
function Read-ConfigurationStep {
    if (-not $Script:Plan.ContainsKey('DbHost')) {
        if ($Script:ExistingConfig) {
            Read-DatabaseAnswers
        } else {
            Read-DatabaseAnswers
            Write-Warning 'No PostgreSQL role or database will be created by this run because step 1 was skipped.'
        }
    }
    $Interface = Read-TextValue 'HTTP listen interface (127.0.0.1 only local; 0.0.0.0 all interfaces)' (Existing-Value 'http_interface' '127.0.0.1')
    if ($Interface -match '\s') { throw 'http_interface must not contain spaces.' }
    $NonLocal = -not (Test-LoopbackAddress $Interface)
    $PortText = Existing-Value 'http_port' '8700'
    $DefaultHttpPort = 8700
    $Parsed = 0
    if ([int]::TryParse($PortText, [ref]$Parsed) -and $Parsed -ge 1 -and $Parsed -le 65535) { $DefaultHttpPort = $Parsed }
    $HttpPort = Read-WholeNumber 'HTTP port' $DefaultHttpPort 1 65535

    $CurrentTls = 'none'
    if ((Existing-Value 'acme_directory') -ne '') { $CurrentTls = 'acme' }
    elseif ((Existing-Value 'certificate') -ne '') { $CurrentTls = 'certificate' }
    elseif ((Existing-Value 'https') -match '^(?i:true|yes|on|1)$') { $CurrentTls = 'own' }
    $DefaultTls = $CurrentTls
    if ($NonLocal -and $DefaultTls -eq 'none') { $DefaultTls = 'own' }
    $TlsMode = Read-Choice 'HTTPS mode (none=plain HTTP on loopback, own=Strata certificate, certificate=provided pair, acme=ACME)' @('none', 'own', 'certificate', 'acme') $DefaultTls
    if ($NonLocal -and $TlsMode -eq 'none') {
        Write-Warning 'Strata encrypts non-loopback listeners even when https is false; choose own, certificate or acme.'
        $TlsMode = Read-Choice 'HTTPS mode' @('own', 'certificate', 'acme') 'own'
    }
    $Certificate = ''
    $CertificateKey = ''
    $AcmeDirectory = ''
    $AcmeNames = ''
    $AcmeEmail = ''
    $AcmeTerms = ''
    $Https = 'False'
    if ($TlsMode -eq 'own') {
        $Https = 'True'
    } elseif ($TlsMode -eq 'certificate') {
        $Https = 'True'
        $Certificate = Read-TextValue 'Certificate PEM file (full path)' (Existing-Value 'certificate') -AbsolutePath
        $CertificateKey = Read-TextValue 'Certificate private key PEM file (full path)' (Existing-Value 'certificate_key') -AbsolutePath
        if (-not [IO.File]::Exists($Certificate)) { throw "Certificate file not found: $Certificate" }
        if (-not [IO.File]::Exists($CertificateKey)) { throw "Certificate key file not found: $CertificateKey" }
        Assert-PrivateKeyNotShared $CertificateKey 'The certificate private key'
    } elseif ($TlsMode -eq 'acme') {
        if ($Script:Plan['DbFilter'] -ne '') {
            throw 'ACME asks for one database; dbfilter cannot be combined with it.'
        }
        if (-not $NonLocal) {
            throw 'ACME needs a non-loopback http_interface so the certificate authority can reach the challenge port.'
        }
        $Https = 'True'
        $AcmeDirectory = Read-TextValue 'ACME directory HTTPS URL' (Existing-Value 'acme_directory' 'https://acme-v02.api.letsencrypt.org/directory')
        if ($AcmeDirectory -notmatch '^https://') { throw 'acme_directory must be an https:// URL.' }
        $AcmeNames = Read-TextValue 'ACME names, comma-separated' (Existing-Value 'acme_names')
        if ($AcmeNames -eq '') { throw 'acme_names is required for ACME.' }
        $AcmeEmail = Read-TextValue 'ACME contact email (may be blank)' (Existing-Value 'acme_email') -AllowEmpty
        $AcmeTerms = Read-TextValue 'ACME terms URL you have read and agree to' (Existing-Value 'acme_agree_terms')
        if ($AcmeTerms -notmatch '^https://') { throw 'acme_agree_terms must be the https:// URL of terms you have read.' }
    }

    $DefaultData = Join-Path $Script:StateRoot 'data'
    $DataDir = Read-TextValue 'Data folder' (Existing-Value 'data_dir' $DefaultData) -AbsolutePath
    Assert-SafeStateFolder $DataDir 'data_dir'
    $Many = ($Script:Plan['DbFilter'] -ne '')
    $CurrentFiles = Existing-Value 'files_dir'
    if ($Many) {
        Write-Host 'files_dir is left blank because Strata forbids it with dbfilter.'
        $FilesDir = ''
    } else {
        $DerivedFiles = Join-Path $DataDir ('filestore\' + $Script:Plan['DbName'])
        $DefaultFiles = $CurrentFiles
        if ($DefaultFiles -eq '') { $DefaultFiles = $DerivedFiles }
        $FilesDir = Read-TextValue 'Files folder (type - to let Strata derive it from data_dir)' $DefaultFiles -AbsolutePath -Clearable
    }
    $DefaultSecrets = Join-Path $Script:StateRoot 'secrets'
    $SecretsDir = Read-TextValue 'Secrets key folder (secrets_dir)' (Existing-Value 'secrets_dir' $DefaultSecrets) -AbsolutePath
    Assert-SafeStateFolder $FilesDir 'files_dir'
    Assert-SafeStateFolder $SecretsDir 'secrets_dir'
    Assert-DistinctStateFolders $DataDir $FilesDir $SecretsDir
    $DefaultAddons = Join-Path $Script:ProgramDir 'apps'
    $AddonsPath = Read-TextValue 'Mounted apps folder (addons_path)' (Existing-Value 'addons_path' $DefaultAddons) -AbsolutePath
    Assert-AdminOnlyInsideProgram $AddonsPath 'addons_path'
    $DefaultClient = Join-Path $Script:ProgramDir 'client'
    if ($Script:Plan.ContainsKey('ReleaseLayout')) { $DefaultClient = Join-Path $Script:ProgramDir $Script:Plan['ReleaseLayout']['ClientRelative'] }
    $ClientDefault = Existing-Value 'client_dir' $DefaultClient
    if ($Script:Plan.ContainsKey('DoStrata') -and $Script:Plan['DoStrata']) { $ClientDefault = $DefaultClient }
    $ClientDir = Read-TextValue 'Built web client folder (client_dir)' $ClientDefault -AbsolutePath
    Assert-AdminOnlyInsideProgram $ClientDir 'client_dir'

    $LimitTime = Read-WholeNumber 'limit_time_real (seconds per request database statement; 0 = no limit)' (Read-ExistingInt 'limit_time_real' 120) 0 86400
    $LimitMemory = Read-WholeNumber 'limit_memory_mb (0 = no limit)' (Read-ExistingInt 'limit_memory_mb' 0) 0 1048576
    $CronThreads = Read-WholeNumber 'max_cron_threads (0 = none)' (Read-ExistingInt 'max_cron_threads' 2) 0 64

    $Sentry = Read-SecretValue 'Sentry DSN (hidden; optional)' (Existing-Value 'sentry_dsn') 0 -AllowClear
    $MonitorUrl = Read-TextValue 'Monitor hub URL (blank disables)' (Existing-Value 'monitor_url') -AllowEmpty -Clearable
    $MonitorKey = ''
    $MonitorName = ''
    if ($MonitorUrl -ne '') {
        if ($MonitorUrl -match '\s') { throw 'monitor_url must not contain spaces.' }
        $MonitorKey = Read-SecretValue 'Monitor hub report key (hidden)' (Existing-Value 'monitor_key') 32
        if ($MonitorKey -notmatch '^[\x21-\x7E]{32,512}$') { throw 'monitor_key must be 32 to 512 printable ASCII characters without spaces.' }
        $MonitorName = Read-TextValue 'Monitor server name (optional)' (Existing-Value 'monitor_name') -AllowEmpty
        if ($MonitorName -ne '' -and $MonitorName -notmatch '^[A-Za-z0-9._-]{1,64}$') { throw 'monitor_name must be 1 to 64 letters, digits, dots, underscores or hyphens.' }
    }
    $RedisUrl = Existing-Value 'redis_url' ''
    $RedisUser = Existing-Value 'redis_user' ''
    $RedisPassword = Existing-Value 'redis_password' ''
    $RedisCaFile = Existing-Value 'redis_ca_file' ''
    if ($Script:Plan.ContainsKey('RedisUrl')) {
        $RedisUrl = [string]$Script:Plan['RedisUrl']
        $RedisUser = [string]$Script:Plan['RedisUser']
        $RedisPassword = [string]$Script:Plan['RedisPassword']
        $RedisCaFile = [string]$Script:Plan['RedisCaFile']
    }
    $Script:Plan['Cfg'] = @{
        db_host = $Script:Plan['DbHost']; db_port = [string]$Script:Plan['DbPort'];
        db_user = $Script:Plan['DbUser']; db_password = $Script:Plan['DbPassword']; db_sslmode = $Script:Plan['DbSslMode'];
        db_name = $Script:Plan['DbName']; dbfilter = $Script:Plan['DbFilter'];
        list_db = (ConvertTo-ConfigBool $Script:Plan['ListDb']);
        redis_url = $RedisUrl; redis_user = $RedisUser; redis_password = $RedisPassword; redis_ca_file = $RedisCaFile;
        http_interface = $Interface; http_port = [string]$HttpPort; https = $Https;
        certificate = $Certificate; certificate_key = $CertificateKey;
        acme_directory = $AcmeDirectory; acme_names = $AcmeNames; acme_email = $AcmeEmail; acme_agree_terms = $AcmeTerms;
        data_dir = $DataDir; files_dir = $FilesDir; secrets_dir = $SecretsDir;
        addons_path = $AddonsPath; client_dir = $ClientDir;
        limit_time_real = [string]$LimitTime; limit_memory_mb = [string]$LimitMemory; max_cron_threads = [string]$CronThreads;
        sentry_dsn = $Sentry; monitor_url = $MonitorUrl; monitor_key = $MonitorKey; monitor_name = $MonitorName
    }
    $Script:ChangeAdmin = $true
    if ($Script:ExistingAdminHash -ne '') {
        $ChangeAdmin = Read-YesNo 'Change the master password (admin_passwd)?' $false
        if (-not $ChangeAdmin) { $Script:ChangeAdmin = $false }
    }
    if ($Script:ChangeAdmin) {
        $Script:NewAdminPassword = Read-NewSecret 'New master password for the database manager (hidden, at least 12 characters)' 12 -PrintableOnly
    }
}

# Reads an existing bounded integer or returns the fallback.
function Read-ExistingInt {
    param([string]$Name, [int]$Fallback)
    $Text = Existing-Value $Name ''
    $Value = 0
    if ([int]::TryParse($Text, [ref]$Value)) { return $Value }
    return $Fallback
}

# Maps generic Windows file rights to the specific rights they stand for.
function ConvertTo-SpecificFileRights {
    param([int]$Rights)
    if (($Rights -band 0x10000000) -ne 0) { $Rights = $Rights -bor 0x001F01FF }
    if (($Rights -band 0x40000000) -ne 0) { $Rights = $Rights -bor 0x00120116 }
    if (($Rights -band 0x80000000) -ne 0) { $Rights = $Rights -bor 0x00120089 }
    if (($Rights -band 0x20000000) -ne 0) { $Rights = $Rights -bor 0x001200A0 }
    return $Rights
}

# Returns the security identifier of an access rule's principal, or an empty string when it cannot be resolved.
function Get-AccessRuleSid {
    param($Rule)
    try { return $Rule.IdentityReference.Translate([Security.Principal.SecurityIdentifier]).Value } catch { return '' }
}

# Refuses a certificate private key that grants access to any account other than Administrators, SYSTEM, TrustedInstaller or the service.
function Assert-PrivateKeyNotShared {
    param([string]$Path, [string]$What)
    $Allowed = @($Script:AdministratorsSid, $Script:SystemSid, $Script:TrustedInstallerSid)
    $ServiceSid = Get-LocalAccountSid $Script:ServiceAccountName
    if ($ServiceSid -ne '') { $Allowed += $ServiceSid }
    foreach ($Rule in @((Get-Acl -LiteralPath $Path).Access)) {
        if ($Rule.AccessControlType -ne [Security.AccessControl.AccessControlType]::Allow) { continue }
        $Rights = ConvertTo-SpecificFileRights ([int]$Rule.FileSystemRights)
        if (($Rights -band 0x000FFFFF) -eq 0) { continue }
        $RuleSid = Get-AccessRuleSid $Rule
        if ($RuleSid -notin $Allowed) {
            throw ("{0} grants access to {1}; restrict it to Administrators, SYSTEM and {2} before using it: {3}" -f $What, $Rule.IdentityReference.Value, $Script:ServiceAccountName, $Path)
        }
    }
}

# review: adds an explicit read right for the service account on a provided key or CA file when its current access lists do not already let it read; broad private-key access is refused, never removed.
function Grant-ServiceFileReadAccess {
    param([string]$Path, [string]$What)
    if ($Script:ServiceAccountSid -eq '') { throw "The service account is needed to check read access to $Path." }
    $Acl = Get-Acl -LiteralPath $Path
    $ServiceSids = @($Script:ServiceAccountSid, $Script:UsersSid, 'S-1-1-0', 'S-1-5-11', 'S-1-5-3', 'S-1-2-0')
    $Allowed = $false
    foreach ($Rule in @($Acl.Access)) {
        $RuleSid = Get-AccessRuleSid $Rule
        if ($RuleSid -notin $ServiceSids) { continue }
        $Rights = ConvertTo-SpecificFileRights ([int]$Rule.FileSystemRights)
        if (($Rights -band 0x00020089) -eq 0) { continue }
        if ($Rule.AccessControlType -eq [Security.AccessControl.AccessControlType]::Deny) {
            throw ("{0} denies read access to {1}; remove that rule before using it: {2}" -f $What, $Script:ServiceAccountName, $Path)
        }
        $Allowed = $true
    }
    if ($Allowed) { return }
    $Service = New-Object System.Security.Principal.SecurityIdentifier($Script:ServiceAccountSid)
    $Rule = New-Object System.Security.AccessControl.FileSystemAccessRule($Service, [System.Security.AccessControl.FileSystemRights]::Read, [System.Security.AccessControl.AccessControlType]::Allow)
    $Acl.AddAccessRule($Rule)
    Set-Acl -LiteralPath $Path -AclObject $Acl
    Add-Change ("Allowed {0} to read {1}" -f $Script:ServiceAccountName, $Path)
}

# Checks the private key is not shared and that the service account can read the provided key and Redis CA file.
function Protect-CertificateFiles {
    param([hashtable]$Configuration)
    $KeyPath = [string]$Configuration['certificate_key']
    $CaPath = [string]$Configuration['redis_ca_file']
    if ($KeyPath -ne '') {
        Assert-PrivateKeyNotShared $KeyPath 'The certificate private key'
        if ($Script:ServiceAccountSid -ne '') { Grant-ServiceFileReadAccess $KeyPath 'The certificate private key' }
    }
    if ($CaPath -ne '' -and $Script:ServiceAccountSid -ne '') {
        Grant-ServiceFileReadAccess $CaPath 'The Redis CA file'
    }
}

# Confirms the interactive plan before any machine change.
function Show-ConfirmedPlan {
    Write-Host ''
    Write-Host 'The installer is ready to apply the answers above.'
    Write-Host 'It will stop the Strata task during an update and may install the packages you approved.'
    if (-not (Read-YesNo 'Apply these changes now?' $false)) {
        Write-Host 'Cancelled. No changes were made.'
        exit 0
    }
}

# Returns the pinned SHA-256 of an official EDB installer file name.
function Get-PinnedInstallerHash {
    param([string]$FileName)
    foreach ($Name in $Script:PostgresInstallerHashes.Keys) {
        if ([string]$Name -ieq $FileName) {
            $Hash = ([string]$Script:PostgresInstallerHashes[$Name]).Trim().ToLowerInvariant()
            if ($Hash -match '^[0-9a-f]{64}$') { return $Hash }
            throw "The SHA-256 pinned for $Name at the top of this script is not filled in (64 hexadecimal digits are needed); refusing to use an unpinned PostgreSQL installer."
        }
    }
    throw "No SHA-256 is pinned for PostgreSQL installer file '$FileName' at the top of this script; refusing to download or run it."
}

# Refuses an installer URL that is not HTTPS, carries user information, or is outside the official EDB and PostgreSQL hosts.
function Assert-AllowedInstallerUri {
    param([Uri]$Uri)
    if ($Uri.Scheme -ne 'https') { throw 'The official installer URL must use HTTPS.' }
    if ($Uri.UserInfo -ne '') { throw 'The installer URL must not contain a user name or password.' }
    $HostName = $Uri.Host.ToLowerInvariant()
    # review: downloads are restricted to official EDB/PostgreSQL domains over HTTPS, to a pinned hash and exact signer.
    if (-not ($HostName -eq 'enterprisedb.com' -or $HostName.EndsWith('.enterprisedb.com') -or $HostName -eq 'postgresql.org' -or $HostName.EndsWith('.postgresql.org'))) {
        throw 'Only official enterprisedb.com or postgresql.org HTTPS installer URLs are accepted.'
    }
}

# Downloads an installer into a file, following at most five manually checked HTTPS redirects on official hosts.
function Save-InstallerDownload {
    param([Uri]$Uri, [string]$Path)
    $Current = $Uri
    for ($Redirects = 0; ; ) {
        $Request = [Net.HttpWebRequest]::Create($Current)
        $Request.AllowAutoRedirect = $false
        $Request.Method = 'GET'
        $Request.Timeout = 60000
        $Request.ReadWriteTimeout = 60000
        $Response = $null
        try {
            try {
                $Response = [Net.HttpWebResponse]$Request.GetResponse()
            } catch [Net.WebException] {
                if ($null -eq $_.Exception.Response) { throw }
                $Response = [Net.HttpWebResponse]$_.Exception.Response
            }
            $Code = [int]$Response.StatusCode
            if ($Code -in @(301, 302, 303, 307, 308)) {
                $Location = ([string]$Response.Headers['Location']).Trim()
                if ($Location -eq '') { throw 'The PostgreSQL installer redirect had no Location header.' }
                if ($Redirects -ge 5) { throw 'The PostgreSQL installer URL redirected more than 5 times; refusing to follow.' }
                $Next = $null
                if (-not [Uri]::TryCreate($Current, $Location, [ref]$Next)) {
                    throw 'The PostgreSQL installer redirect had an invalid Location header.'
                }
                Assert-AllowedInstallerUri $Next
                $Current = $Next
                $Redirects++
                continue
            }
            if ($Code -ne 200) { throw ("The PostgreSQL installer download returned HTTP {0}." -f $Code) }
            $ResponseStream = $Response.GetResponseStream()
            $FileStream = [IO.File]::Open($Path, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
            try { $ResponseStream.CopyTo($FileStream) } finally { $FileStream.Dispose(); $ResponseStream.Dispose() }
            return
        } finally {
            if ($null -ne $Response) { $Response.Close() }
        }
    }
}

# Makes a fresh folder under ProgramData that only administrators and SYSTEM may change.
function New-AdministratorsOnlyFolder {
    param([string]$Prefix)
    $Path = Join-Path $env:ProgramData ($Prefix + '-' + [Guid]::NewGuid().ToString('N'))
    [IO.Directory]::CreateDirectory($Path) | Out-Null
    if (Test-ReparsePoint $Path) { throw "The new download folder is a reparse point: $Path" }
    if ((Get-PathOwnerSid $Path) -ne $Script:AdministratorsSid) {
        throw "The new download folder is not owned by Administrators: $Path"
    }
    Set-ExplicitAccessList -Path $Path -IsDirectory $true -Level 'read' -ServiceSid '' -GrantSystem $true
    Assert-AdminOnlyDirectory $Path $Prefix
    if (@([IO.Directory]::GetFileSystemEntries($Path)).Count -ne 0) {
        throw "The new Administrators-only folder already contains entries: $Path"
    }
    return $Path
}

# Finds the Windows service that runs the newly installed PostgreSQL data directory.
function Get-PostgresWindowsService {
    param([string]$DataDirectory)
    $Target = [IO.Path]::GetFullPath($DataDirectory.Replace('/', '\')).TrimEnd('\').ToLowerInvariant()
    $Services = @(Get-CimInstance -ClassName Win32_Service -ErrorAction Stop | Where-Object {
        $_.PathName -and ([string]$_.PathName).Replace('/', '\').ToLowerInvariant().Contains($Target)
    })
    if ($Services.Count -ne 1) {
        throw "Could not identify the PostgreSQL Windows service for data directory $DataDirectory; set listen_addresses = 'localhost' in its configuration, restart it and rerun."
    }
    if ($Services[0].Name -notmatch '^(?i:postgresql)') {
        throw "The service $($Services[0].Name) using $DataDirectory is not a PostgreSQL service; set listen_addresses = 'localhost' manually and rerun."
    }
    return $Services[0]
}

# Restarts a PostgreSQL service and waits for it to run again.
function Restart-PostgresWindowsService {
    param([string]$ServiceName)
    Restart-Service -Name $ServiceName -Force -ErrorAction Stop
    $Running = $false
    for ($Attempt = 0; $Attempt -lt 60; $Attempt++) {
        Start-Sleep -Milliseconds 500
        $Current = Get-Service -Name $ServiceName -ErrorAction Stop
        if ($Current.Status -eq 'Running') { $Running = $true; break }
    }
    if (-not $Running) { throw "PostgreSQL service $ServiceName did not return to Running after changing listen_addresses." }
}

# Whether a pg_hba.conf address field is loopback only.
function Test-LoopbackHbaAddress {
    param([string]$Address)
    $Value = $Address.Trim()
    if ($Value -match '^(?i:127\.0\.0\.1)(/32)?$' -or $Value -match '^(?i:127\.0\.0\.0)/8$' -or $Value -match '^(?i:::1)(/128)?$') { return $true }
    return $false
}

# Refuses a pg_hba.conf that allows anything other than loopback connections.
function Assert-PostgresLoopbackHba {
    param([string]$Path)
    if (-not [IO.File]::Exists($Path)) { throw "PostgreSQL's pg_hba.conf was not found at $Path." }
    $Number = 0
    foreach ($Line in [IO.File]::ReadAllLines($Path)) {
        $Number++
        $Trimmed = $Line.Trim()
        if ($Trimmed -eq '' -or $Trimmed.StartsWith('#')) { continue }
        $Tokens = @($Trimmed -split '\s+')
        $Type = $Tokens[0].ToLowerInvariant()
        if ($Type -in @('include', 'include_dir', 'include_if_exists')) {
            throw "pg_hba.conf line ${Number} includes another file; refusing until $Path contains only loopback rules."
        }
        if ($Type -eq 'local') { continue }
        if ($Type -notin @('host', 'hostssl', 'hostnossl', 'hostgssenc', 'hostnogssenc') -or $Tokens.Count -lt 5) {
            throw "pg_hba.conf line ${Number} is not a recognized local or host rule: $Trimmed"
        }
        foreach ($Part in @($Tokens[3] -split ',')) {
            if (-not (Test-LoopbackHbaAddress $Part)) {
                throw "pg_hba.conf line ${Number} allows non-loopback access ($($Tokens[3])); refusing until $Path holds only loopback rules."
            }
        }
    }
}

# Reports enabled inbound firewall rules that match PostgreSQL or its port.
function Report-PostgresFirewallRules {
    param([string]$DataDirectory, [int]$Port)
    try {
        $Rules = @(Get-NetFirewallRule -Direction Inbound -Action Allow -Enabled True -ErrorAction Stop)
    } catch {
        Write-Warning 'Could not inspect Windows Firewall rules for PostgreSQL; review them manually.'
        return
    }
    $Base = Split-Path -Parent $DataDirectory
    foreach ($Rule in $Rules) {
        $Program = ''
        $LocalPort = ''
        try { $Program = [string](Get-NetFirewallApplicationFilter -AssociatedNetFirewallRule $Rule -ErrorAction Stop).Program } catch { }
        try { $LocalPort = [string](Get-NetFirewallPortFilter -AssociatedNetFirewallRule $Rule -ErrorAction Stop).LocalPort } catch { }
        $MatchesProgram = ($Program -ne '' -and ($Program -match '(?i)\\PostgreSQL\\' -or $Program.StartsWith($Base, [StringComparison]::OrdinalIgnoreCase)))
        $MatchesPort = ($LocalPort -match "(^|[, ])$Port([, ]|$)")
        if ($MatchesProgram -or $MatchesPort) {
            Write-Warning ("Windows Firewall has an enabled inbound allow rule '{0}' matching PostgreSQL (program '{1}', local port '{2}'). Review or disable it if remote connections are not intended." -f $Rule.DisplayName, $Program, $LocalPort)
        }
    }
}

# Runs the PostgreSQL step: optional EDB installation, then role/database setup.
function Invoke-PostgresStep {
    $Install = [bool]$Script:Plan['PgInstall']
    $Port = [int]$Script:Plan['DbPort']
    $SslMode = [string]$Script:Plan['DbSslMode']
    $RealAdminPassword = [string]$Script:Plan['PgAdminPassword']
    $AdminPassword = $RealAdminPassword
    $ThrowawayPassword = ''
    if ($Install) {
        $Source = [string]$Script:Plan['PgInstallerSource']
        $DownloadDir = ''
        $Installer = ''
        $InstallerStream = $null
        try {
            if ($Source -match '^https://') {
                $Uri = $null
                if (-not [Uri]::TryCreate($Source, [UriKind]::Absolute, [ref]$Uri)) { throw 'Invalid installer URL.' }
                Assert-AllowedInstallerUri $Uri
                $FileName = [IO.Path]::GetFileName($Uri.AbsolutePath)
                if ($FileName -notmatch '(?i)\.exe$') {
                    throw 'The installer URL must point to an .exe file.'
                }
                $ExpectedHash = Get-PinnedInstallerHash $FileName
                $DownloadDir = New-AdministratorsOnlyFolder 'Strata-download'
                $Installer = Join-Path $DownloadDir $FileName
                # Add TLS 1.2 only for this download, then put the process setting back.
                $PreviousProtocol = [Net.ServicePointManager]::SecurityProtocol
                try {
                    [Net.ServicePointManager]::SecurityProtocol = $PreviousProtocol -bor [Net.SecurityProtocolType]::Tls12
                    Save-InstallerDownload -Uri $Uri -Path $Installer
                } finally {
                    [Net.ServicePointManager]::SecurityProtocol = $PreviousProtocol
                }
                Add-Change ("Downloaded PostgreSQL installer from {0} (HTTPS, at most 5 checked redirects) into an Administrators-only folder" -f $Uri.Host)
            } else {
                if ($Source -notmatch '(?i)\.exe$') { throw 'The local PostgreSQL installer must be an .exe file.' }
                $FullSource = [IO.Path]::GetFullPath($Source)
                if (-not [IO.File]::Exists($FullSource)) { throw "Local PostgreSQL installer not found: $FullSource" }
                if (Test-ReparsePoint $FullSource) { throw "The local PostgreSQL installer cannot be a reparse point: $FullSource" }
                $FileName = [IO.Path]::GetFileName($FullSource)
                $ExpectedHash = Get-PinnedInstallerHash $FileName
                $DownloadDir = New-AdministratorsOnlyFolder 'Strata-download'
                $Installer = Join-Path $DownloadDir $FileName
                $SourceStream = [IO.File]::Open($FullSource, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
                try {
                    $OutStream = [IO.File]::Open($Installer, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
                    try { $SourceStream.CopyTo($OutStream) } finally { $OutStream.Dispose() }
                } finally {
                    $SourceStream.Dispose()
                }
                Add-Change 'Copied the local PostgreSQL installer into an Administrators-only folder'
            }
            if (-not [IO.File]::Exists($Installer)) { throw "The PostgreSQL installer file is missing: $Installer" }
            $InstallerStream = [IO.File]::Open($Installer, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
            $ActualHash = Get-StreamSha256 $InstallerStream
            if ($ActualHash -cne $ExpectedHash) {
                throw ("The PostgreSQL installer's SHA-256 is {0}, not the pinned {1}; refusing to run it." -f $ActualHash, $ExpectedHash)
            }
            $Signature = Get-AuthenticodeSignature -LiteralPath $Installer
            if ($Signature.Status -ne 'Valid') {
                throw ("The PostgreSQL installer's Authenticode signature is not valid ({0})." -f $Signature.Status)
            }
            if (-not $Signature.SignerCertificate) { throw 'The PostgreSQL installer has no signer certificate.' }
            if ($Signature.SignerCertificate.Subject -cne $Script:PostgresSignerSubject) {
                throw ("The PostgreSQL installer's signer is '{0}', not the exact expected '{1}'." -f $Signature.SignerCertificate.Subject, $Script:PostgresSignerSubject)
            }
            # W4: EDB receives only a random throwaway superuser password on its command line.
            $ThrowawayPassword = New-RandomPassword
            $ArgLine = Join-Arguments @(
                '--mode', 'unattended',
                '--unattendedmodeui', 'none',
                '--enable-components', 'server,commandlinetools',
                '--disable-components', 'pgAdmin,stackbuilder',
                '--create_shortcuts', '0',
                '--serverport', [string]$Port,
                '--superaccount', 'postgres',
                '--superpassword', [string]$ThrowawayPassword
            )
            $SavedEnvironment = @{}
            $EnvironmentNames = @([Environment]::GetEnvironmentVariables().Keys | Where-Object {
                $Name = [string]$_
                ($Name -match '^(?i:PG)') -or ($Name -match '^(?i:STRATA_)') -or ($Name -match '^(?i:AWS_)') -or
                ($Name -match '^(?i:REDISCLI_)')
            })
            foreach ($Name in $EnvironmentNames) {
                $Key = [string]$Name
                $SavedEnvironment[$Key] = [Environment]::GetEnvironmentVariable($Key)
                [Environment]::SetEnvironmentVariable($Key, $null)
            }
            try {
                $Process = Start-Process -FilePath $Installer -ArgumentList $ArgLine -Wait -PassThru
            } finally {
                foreach ($Name in $SavedEnvironment.Keys) {
                    [Environment]::SetEnvironmentVariable([string]$Name, [string]$SavedEnvironment[$Name])
                }
            }
            if ($Process.ExitCode -ne 0) {
                throw ("The official PostgreSQL installer exited with code {0}." -f $Process.ExitCode)
            }
            Add-Change ("Installed PostgreSQL from the EDB installer (port {0}); the installer registered its own Windows service" -f $Port)
        } finally {
            if ($null -ne $InstallerStream) { $InstallerStream.Dispose() }
            if ($DownloadDir -ne '' -and [IO.Directory]::Exists($DownloadDir)) {
                Remove-Item -LiteralPath $DownloadDir -Recurse -Force -ErrorAction SilentlyContinue
            }
        }
    }

    $Psql = Find-Psql
    if ($Psql -eq '') {
        throw 'psql.exe was not found in an Administrators-only folder. Install PostgreSQL client tools and rerun.'
    }
    $HostName = [string]$Script:Plan['DbHost']
    $User = [string]$Script:Plan['DbUser']
    $Password = [string]$Script:Plan['DbPassword']
    $AdminUser = [string]$Script:Plan['PgAdminUser']
    $DbName = [string]$Script:Plan['DbName']
    $Many = ([string]$Script:Plan['DbFilter'] -ne '')
    $NeedCreateDb = ($Many -or [bool]$Script:Plan['ListDb'])
    if ($Install) {
        $Ready = $false
        for ($Attempt = 0; $Attempt -lt 30; $Attempt++) {
            $Probe = Invoke-Psql -Psql $Psql -HostName $HostName -Port $Port -User $AdminUser -Database 'postgres' -Sql 'SELECT 1;' -Password $ThrowawayPassword -SslMode $SslMode
            if ($Probe.ExitCode -eq 0) { $Ready = $true; break }
            Start-Sleep -Seconds 1
        }
        if (-not $Ready) { throw 'The newly installed PostgreSQL server did not accept the superuser connection.' }
        $DataResult = Invoke-Psql -Psql $Psql -HostName $HostName -Port $Port -User $AdminUser -Database 'postgres' -Sql 'SHOW data_directory;' -Password $ThrowawayPassword -SslMode $SslMode
        if ($DataResult.ExitCode -ne 0) { throw ("Could not find PostgreSQL's data directory: {0}" -f $DataResult.Err.Trim()) }
        $DataDirectory = ($DataResult.Out -split "\r?\n" | Where-Object { $_.Trim() -ne '' } | Select-Object -First 1).Trim()
        $DataDirectory = [IO.Path]::GetFullPath($DataDirectory.Replace('/', '\'))
        $ListenSql = "ALTER SYSTEM SET listen_addresses = 'localhost';"
        $Listen = Invoke-Psql -Psql $Psql -HostName $HostName -Port $Port -User $AdminUser -Database 'postgres' -Sql $ListenSql -Password $ThrowawayPassword -SslMode $SslMode
        if ($Listen.ExitCode -ne 0) { throw ("Could not restrict PostgreSQL to localhost: {0}" -f $Listen.Err.Trim()) }
        $PostgresService = Get-PostgresWindowsService $DataDirectory
        Restart-PostgresWindowsService ([string]$PostgresService.Name)
        $Ready = $false
        for ($Attempt = 0; $Attempt -lt 30; $Attempt++) {
            $Probe = Invoke-Psql -Psql $Psql -HostName $HostName -Port $Port -User $AdminUser -Database 'postgres' -Sql 'SELECT 1;' -Password $ThrowawayPassword -SslMode $SslMode
            if ($Probe.ExitCode -eq 0) { $Ready = $true; break }
            Start-Sleep -Seconds 1
        }
        if (-not $Ready) { throw 'The new PostgreSQL server did not restart after listen_addresses was set to localhost.' }
        $HbaPath = Join-Path $DataDirectory 'pg_hba.conf'
        Assert-PostgresLoopbackHba $HbaPath
        Report-PostgresFirewallRules $DataDirectory $Port
        $Verifier = Get-ScramSha256Verifier -Password $RealAdminPassword
        $AlterSql = 'ALTER ROLE postgres PASSWORD ' + (ConvertTo-SqlLiteral $Verifier) + ';'
        $Alter = Invoke-Psql -Psql $Psql -HostName $HostName -Port $Port -User $AdminUser -Database 'postgres' -Sql $AlterSql -Password $ThrowawayPassword -SslMode $SslMode
        if ($Alter.ExitCode -ne 0) {
            throw ("Could not set the PostgreSQL superuser password: {0}" -f (Hide-Secret $Alter.Err $ThrowawayPassword).Trim())
        }
        $AdminPassword = $RealAdminPassword
        $CheckAdmin = Invoke-Psql -Psql $Psql -HostName $HostName -Port $Port -User $AdminUser -Database 'postgres' -Sql 'SELECT 1;' -Password $AdminPassword -SslMode $SslMode
        if ($CheckAdmin.ExitCode -ne 0) {
            throw ("The PostgreSQL superuser password was changed but the new password did not connect: {0}" -f (Hide-Secret $CheckAdmin.Err $AdminPassword).Trim())
        }
        Add-Change 'Restricted the new PostgreSQL server to localhost and checked pg_hba.conf for loopback-only rules'
    }

    $RoleLiteral = ConvertTo-SqlLiteral $User
    $RoleSql = "SELECT rolname, rolsuper, rolcreatedb, rolcanlogin, rolcreaterole, rolreplication, rolbypassrls FROM pg_roles WHERE rolname = $RoleLiteral;"
    $Role = Invoke-Psql -Psql $Psql -HostName $HostName -Port $Port -User $AdminUser -Database 'postgres' -Sql $RoleSql -Password $AdminPassword -SslMode $SslMode
    if ($Role.ExitCode -ne 0) {
        throw ("Could not inspect PostgreSQL roles: {0}" -f (Hide-Secret (Hide-Secret $Role.Err $Password) $AdminPassword).Trim())
    }
    $RoleLine = ($Role.Out -split "\r?\n" | Where-Object { $_.Trim() -ne '' } | Select-Object -First 1)
    if (-not $RoleLine) {
        # review: this is the one place the installer creates a PostgreSQL role; CREATEDB only when dbfilter or list_db needs it.
        $Verifier = Get-ScramSha256Verifier -Password $Password
        $CreateParts = @('CREATE ROLE', (ConvertTo-SqlIdentifier $User), 'LOGIN')
        if ($NeedCreateDb) { $CreateParts += 'CREATEDB' }
        $CreateParts += @('NOSUPERUSER', 'NOCREATEROLE', 'NOREPLICATION', 'NOBYPASSRLS', 'PASSWORD', ((ConvertTo-SqlLiteral $Verifier) + ';'))
        $CreateSql = $CreateParts -join ' '
        $Made = Invoke-Psql -Psql $Psql -HostName $HostName -Port $Port -User $AdminUser -Database 'postgres' -Sql $CreateSql -Password $AdminPassword -SslMode $SslMode
        if ($Made.ExitCode -ne 0) {
            $SafeError = Hide-Secret (Hide-Secret $Made.Err $Password) $AdminPassword
            throw ("Could not create PostgreSQL role: {0}" -f $SafeError.Trim())
        }
        $RoleAttributes = 'LOGIN NOSUPERUSER NOCREATEROLE NOREPLICATION NOBYPASSRLS'
        if ($NeedCreateDb) { $RoleAttributes = 'LOGIN CREATEDB ' + $RoleAttributes.Substring(6) } else { $RoleAttributes = 'LOGIN NOCREATEDB ' + $RoleAttributes.Substring(6) }
        Add-Change ("Created PostgreSQL role {0} ({1})" -f $User, $RoleAttributes)
    } else {
        $Fields = @($RoleLine.Split('|') | ForEach-Object { $_.Trim() })
        $ExpectedCreatedb = if ($NeedCreateDb) { 't' } else { 'f' }
        if ($Fields.Count -lt 7 -or $Fields[1] -ne 'f' -or $Fields[2] -ne $ExpectedCreatedb -or $Fields[3] -ne 't' -or
            $Fields[4] -ne 'f' -or $Fields[5] -ne 'f' -or $Fields[6] -ne 'f') {
            throw ("PostgreSQL role {0} already exists but is not LOGIN with CREATEDB {1}, never a superuser, CREATEROLE, REPLICATION or BYPASSRLS. Left unchanged; fix it manually or choose another db_user." -f $User, $(if ($NeedCreateDb) { 'needed' } else { 'not needed' }))
        }
        $MemberSql = @"
WITH RECURSIVE MemberRoles(roleid) AS (
    SELECT m.roleid FROM pg_auth_members m
    WHERE m.member = (SELECT oid FROM pg_roles WHERE rolname = $RoleLiteral)
    UNION
    SELECT m.roleid FROM pg_auth_members m JOIN MemberRoles x ON m.member = x.roleid
)
SELECT g.rolname FROM pg_roles g JOIN MemberRoles x ON g.oid = x.roleid
WHERE g.rolname LIKE 'pg\_%' OR g.rolsuper OR g.rolcreaterole OR g.rolcreatedb OR g.rolreplication OR g.rolbypassrls
ORDER BY g.rolname;
"@
        $Member = Invoke-Psql -Psql $Psql -HostName $HostName -Port $Port -User $AdminUser -Database 'postgres' -Sql $MemberSql -Password $AdminPassword -SslMode $SslMode
        if ($Member.ExitCode -ne 0) { throw ("Could not inspect PostgreSQL role memberships: {0}" -f $Member.Err.Trim()) }
        $UnsafeRoles = (@($Member.Out -split "\r?\n" | Where-Object { $_.Trim() -ne '' } | ForEach-Object { $_.Trim() }) -join ', ')
        if ($UnsafeRoles -ne '') {
            throw ("PostgreSQL role {0} is a member of privileged or predefined role(s): {1}. Left unchanged; remove those memberships or choose another db_user." -f $User, $UnsafeRoles)
        }
    }

    if (-not $Many) {
        $DbSql = "SELECT pg_get_userbyid(datdba) FROM pg_database WHERE datname = " + (ConvertTo-SqlLiteral $DbName) + ";"
        $Db = Invoke-Psql -Psql $Psql -HostName $HostName -Port $Port -User $AdminUser -Database 'postgres' -Sql $DbSql -Password $AdminPassword -SslMode $SslMode
        if ($Db.ExitCode -ne 0) { throw ("Could not inspect PostgreSQL databases: {0}" -f (Hide-Secret (Hide-Secret $Db.Err $Password) $AdminPassword).Trim()) }
        $Owner = ($Db.Out -split "\r?\n" | Where-Object { $_.Trim() -ne '' } | Select-Object -First 1)
        if (-not $Owner) {
            $DbIdent = ConvertTo-SqlIdentifier $DbName
            $UserIdent = ConvertTo-SqlIdentifier $User
            $CreateDbSql = "CREATE DATABASE $DbIdent OWNER $UserIdent ENCODING 'UTF8' TEMPLATE template0;"
            $MadeDb = Invoke-Psql -Psql $Psql -HostName $HostName -Port $Port -User $AdminUser -Database 'postgres' -Sql $CreateDbSql -Password $AdminPassword -SslMode $SslMode
            if ($MadeDb.ExitCode -ne 0) { throw ("Could not create PostgreSQL database: {0}" -f (Hide-Secret (Hide-Secret $MadeDb.Err $Password) $AdminPassword).Trim()) }
            $RevokeConnect = Invoke-Psql -Psql $Psql -HostName $HostName -Port $Port -User $AdminUser -Database 'postgres' -Sql "REVOKE CONNECT ON DATABASE $DbIdent FROM PUBLIC;" -Password $AdminPassword -SslMode $SslMode
            if ($RevokeConnect.ExitCode -ne 0) { throw ("Could not revoke PUBLIC CONNECT on the new database: {0}" -f $RevokeConnect.Err.Trim()) }
            $RevokeSchema = Invoke-Psql -Psql $Psql -HostName $HostName -Port $Port -User $AdminUser -Database $DbName -Sql "REVOKE CREATE ON SCHEMA public FROM PUBLIC; ALTER SCHEMA public OWNER TO $UserIdent;" -Password $AdminPassword -SslMode $SslMode
            if ($RevokeSchema.ExitCode -ne 0) { throw ("Could not restrict the new database's public schema: {0}" -f $RevokeSchema.Err.Trim()) }
            Add-Change ("Created PostgreSQL database {0} owned by {1}, with PUBLIC CONNECT and public-schema CREATE revoked" -f $DbName, $User)
        } elseif ($Owner.Trim() -ne $User) {
            throw ("PostgreSQL database {0} already exists and is owned by {1}, not {2}. Left unchanged." -f $DbName, $Owner.Trim(), $User)
        }
    }

    # Verify the Strata role's actual connection settings without saving them anywhere.
    $CheckDb = if ($Many) { 'postgres' } else { $DbName }
    $Check = Invoke-Psql -Psql $Psql -HostName $HostName -Port $Port -User $User -Database $CheckDb -Sql 'SELECT 1;' -Password $Password -SslMode $SslMode
    if ($Check.ExitCode -ne 0 -or $Check.Out.Trim() -ne '1') {
        throw ("The PostgreSQL role {0} could not connect with the supplied password/database settings. {1}" -f $User, (Hide-Secret $Check.Err $Password).Trim())
    }
    Add-Change ("Verified PostgreSQL connection as non-superuser role {0}" -f $User)
}

# Reports the Redis step. On Windows nothing is installed or contacted; the settings are written with the configuration.
function Invoke-RedisStep {
    $Url = [string]$Script:Plan['RedisUrl']
    if ($Url -eq '') {
        Add-Change 'Redis: shared Redis settings left out of strata.conf; nothing installed or contacted'
    } else {
        Add-Change ("Redis: wrote shared Redis settings for {0} to strata.conf; nothing installed or contacted" -f $Url)
    }
}

# Replaces a file or directory DACL with exactly the principals this installer allows.
function Set-ExplicitAccessList {
    param(
        [string]$Path,
        [bool]$IsDirectory,
        [string]$Level,
        [string]$ServiceSid = '',
        [bool]$GrantSystem = $true
    )
    $Acl = Get-Acl -LiteralPath $Path
    $Acl.SetAccessRuleProtection($true, $false)
    foreach ($Rule in @($Acl.Access)) {
        [void]$Acl.RemoveAccessRuleSpecific($Rule)
    }
    if ($IsDirectory) {
        $Inheritance = [System.Security.AccessControl.InheritanceFlags]'ContainerInherit, ObjectInherit'
    } else {
        $Inheritance = [System.Security.AccessControl.InheritanceFlags]::None
    }
    $Propagation = [System.Security.AccessControl.PropagationFlags]::None
    $Allow = [System.Security.AccessControl.AccessControlType]::Allow
    $Full = [System.Security.AccessControl.FileSystemRights]::FullControl
    $AdminSid = New-Object System.Security.Principal.SecurityIdentifier('S-1-5-32-544')
    # review: ownership moves to Administrators so a previous non-admin owner cannot take the object back via implicit WRITE_DAC.
    $Acl.SetOwner($AdminSid)
    $Acl.AddAccessRule((New-Object System.Security.AccessControl.FileSystemAccessRule($AdminSid, $Full, $Inheritance, $Propagation, $Allow)))
    if ($GrantSystem) {
        $SystemSid = New-Object System.Security.Principal.SecurityIdentifier('S-1-5-18')
        $Acl.AddAccessRule((New-Object System.Security.AccessControl.FileSystemAccessRule($SystemSid, $Full, $Inheritance, $Propagation, $Allow)))
    }
    if ($ServiceSid -ne '') {
        $Service = New-Object System.Security.Principal.SecurityIdentifier($ServiceSid)
        if ($Level -eq 'read') {
            $Rights = [System.Security.AccessControl.FileSystemRights]::ReadAndExecute
        } else {
            $Rights = [System.Security.AccessControl.FileSystemRights]::Modify
        }
        $Acl.AddAccessRule((New-Object System.Security.AccessControl.FileSystemAccessRule($Service, $Rights, $Inheritance, $Propagation, $Allow)))
    }
    Set-Acl -LiteralPath $Path -AclObject $Acl
}

# Describes the exact access rules this installer grants on one protected path.
function Get-ProtectedAccessRules {
    param([bool]$IsDirectory, [string]$Level, [string]$ServiceSid = '', [bool]$GrantSystem = $true)
    $Inheritance = if ($IsDirectory) { 'ContainerInherit, ObjectInherit' } else { 'None' }
    $Rules = New-Object 'System.Collections.Generic.List[string]'
    $Full = ([int][System.Security.AccessControl.FileSystemRights]::FullControl) -band 0x000FFFFF
    $Rules.Add(("{0}|{1}|{2}|None|Allow" -f $Script:AdministratorsSid, $Full, $Inheritance))
    if ($GrantSystem) { $Rules.Add(("{0}|{1}|{2}|None|Allow" -f $Script:SystemSid, $Full, $Inheritance)) }
    if ($ServiceSid -ne '') {
        $Rights = if ($Level -eq 'read') { ([int][System.Security.AccessControl.FileSystemRights]::ReadAndExecute) -band 0x000FFFFF } else { ([int][System.Security.AccessControl.FileSystemRights]::Modify) -band 0x000FFFFF }
        $Rules.Add(("{0}|{1}|{2}|None|Allow" -f $ServiceSid, $Rights, $Inheritance))
    }
    return $Rules
}

# Whether a path already has exactly the protected owner and access rules this installer grants.
function Test-ExplicitAccessList {
    param([string]$Path, [bool]$IsDirectory, [string]$Level, [string]$ServiceSid = '', [bool]$GrantSystem = $true, [bool]$AllowInherited = $false)
    try {
        $Acl = Get-Acl -LiteralPath $Path
        if (-not $AllowInherited -and -not $Acl.AreAccessRulesProtected) { return $false }
        $Owner = $Acl.GetOwner([Security.Principal.SecurityIdentifier]).Value
        if ($Owner -ne $Script:AdministratorsSid -and (-not $AllowInherited -or $Owner -notin @(Get-StateTrustedOwnerSids))) { return $false }
        $Expected = @(Get-ProtectedAccessRules $IsDirectory $Level $ServiceSid $GrantSystem)
        $Actual = New-Object 'System.Collections.Generic.List[string]'
        foreach ($Rule in @($Acl.Access)) {
            if ($Rule.AccessControlType -ne [Security.AccessControl.AccessControlType]::Allow) { return $false }
            $RuleSid = Get-AccessRuleSid $Rule
            if ($RuleSid -eq '') { return $false }
            $Rights = ([int]$Rule.FileSystemRights) -band 0x000FFFFF
            $Actual.Add(("{0}|{1}|{2}|{3}|{4}" -f $RuleSid, $Rights, [string]$Rule.InheritanceFlags, [string]$Rule.PropagationFlags, [string]$Rule.AccessControlType))
        }
        if ($Actual.Count -ne $Expected.Count) { return $false }
        foreach ($Item in $Expected) { if (-not $Actual.Contains($Item)) { return $false } }
        return $true
    } catch {
        return $false
    }
}

# Creates a directory and replaces its DACL, optionally on every existing child.
function Ensure-ProtectedDirectory {
    param(
        [string]$Path,
        [string]$Level,
        [string]$ServiceSid = '',
        [switch]$Recurse
    )
    if (-not [IO.Directory]::Exists($Path)) {
        [IO.Directory]::CreateDirectory($Path) | Out-Null
        Add-Change ("Created folder {0}" -f $Path)
    }
    # review: replace the whole DACL (not only inherited ACEs) on Strata state/data/files/secrets folders with Administrators, SYSTEM and the service SID.
    if (([IO.File]::GetAttributes($Path) -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
        throw "Refusing to change access on a reparse point: $Path"
    }
    if (-not [IO.Directory]::Exists($Path)) { throw "Expected a folder: $Path" }
    $Changed = $false
    if (-not (Test-ExplicitAccessList -Path $Path -IsDirectory $true -Level $Level -ServiceSid $ServiceSid -GrantSystem $true)) {
        Set-ExplicitAccessList -Path $Path -IsDirectory $true -Level $Level -ServiceSid $ServiceSid -GrantSystem $true
        $Changed = $true
    }
    if ($Path.TrimEnd('\') -ieq $Script:StateRoot.TrimEnd('\')) { Initialize-StateMarker }
    if ($Recurse) {
        $Trusted = @(Get-StateTrustedOwnerSids)
        $Stack = New-Object 'System.Collections.Generic.Stack[string]'
        $Stack.Push($Path)
        while ($Stack.Count -gt 0) {
            $Folder = $Stack.Pop()
            foreach ($Entry in [IO.Directory]::GetFileSystemEntries($Folder)) {
                $Attributes = [IO.File]::GetAttributes($Entry)
                if (($Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
                    throw "Refusing to change access below a reparse point: $Entry"
                }
                if ((Get-PathOwnerSid $Entry) -notin $Trusted) {
                    throw "Refusing to change access on an entry owned by an untrusted account: $Entry"
                }
                $IsDirectory = (($Attributes -band [IO.FileAttributes]::Directory) -ne 0)
                if (-not $IsDirectory) { Assert-SingleHardLink $Entry }
                if (-not (Test-ExplicitAccessList -Path $Entry -IsDirectory $IsDirectory -Level $Level -ServiceSid $ServiceSid -GrantSystem $true -AllowInherited $true)) {
                    Set-ExplicitAccessList -Path $Entry -IsDirectory $IsDirectory -Level $Level -ServiceSid $ServiceSid -GrantSystem $true
                }
                if ($IsDirectory) { $Stack.Push($Entry) }
            }
        }
    }
    $AclKey = $Path + '|' + $Level + '|' + $ServiceSid
    if ($Changed -and -not $Script:AclLogged.ContainsKey($AclKey)) {
        $Script:AclLogged[$AclKey] = $true
        if ($Level -eq 'read') {
            $Suffix = if ($ServiceSid -ne '') { ' and the service account' } else { '' }
            Add-Change ("Replaced access list on {0}: Administrators/SYSTEM full{1} (read/traverse)" -f $Path, $Suffix)
        } else {
            Add-Change ("Replaced access list on {0}: Administrators/SYSTEM full and the service account modify" -f $Path)
        }
    }
}

# Ensures the dedicated local service account exists; returns its SID.
function Ensure-ServiceAccount {
    $Account = Get-LocalUser -Name $Script:ServiceAccountName -ErrorAction SilentlyContinue
    if ($Account) {
        if ($Account.Enabled -eq $false) { throw "Local account $($Script:ServiceAccountName) exists but is disabled." }
        if ($Account.Description -ne 'Least-privilege account that runs the Strata server') {
            throw "Local account $($Script:ServiceAccountName) exists but was not made by this installer (its description differs). Remove it or choose a fresh machine."
        }
        foreach ($Group in @(Get-LocalGroup -ErrorAction Stop)) {
            try {
                $Members = @(Get-LocalGroupMember -Group $Group.Name -ErrorAction Stop)
            } catch {
                throw "Could not inspect members of local group '$($Group.Name)' while validating $($Script:ServiceAccountName): $($_.Exception.Message)"
            }
            foreach ($Member in $Members) {
                if ($Member.SID.Value -eq $Account.SID.Value -and $Group.SID.Value -ne $Script:UsersSid) {
                    throw "Local account $($Script:ServiceAccountName) is a member of local group '$($Group.Name)'. Refusing to run Strata with that account; remove it from the group or remove the account."
                }
            }
        }
        $Script:ServiceAccountSid = $Account.SID.Value
        if ($Script:ExistingService) {
            $Task = Get-ScheduledTask -TaskName $Script:TaskName -ErrorAction SilentlyContinue
            Assert-StrataTaskMatches $Task
        }
        return
    }
    if ($Script:ExistingService) {
        throw "The existing scheduled task expects local account $($Script:ServiceAccountName), which is missing. Repair or remove the task before rerunning."
    }
    # review: creates a dedicated local account that remains a normal member of Users; consider denying local/RDP logon in a later version.
    $Plain = New-RandomPassword
    $Secure = ConvertTo-SecureString -String $Plain -AsPlainText -Force
    try {
        $Made = New-LocalUser -Name $Script:ServiceAccountName -Password $Secure `
            -PasswordNeverExpires -AccountNeverExpires -UserMayNotChangePassword `
            -Description 'Least-privilege account that runs the Strata server'
        $Script:ServiceAccountSid = $Made.SID.Value
        $Script:ServiceAccountCreated = $true
        Add-Change ("Created local user {0} for the Strata scheduled task" -f $Script:ServiceAccountName)
        $Script:Plan['ServicePlainPassword'] = $Plain
    } finally {
        # Keep the plain value only until the task is registered, then clear the plan entry.
        $Plain = $null
    }
}

# Refuses an existing scheduled task whose principal or action is not the one this installer makes.
function Assert-StrataTaskMatches {
    param($Task)
    if (-not $Task) { throw "Scheduled task '$($Script:TaskName)' is missing." }
    $ExpectedUser = $env:COMPUTERNAME + '\' + $Script:ServiceAccountName
    if (-not $Task.Principal) { throw "Scheduled task '$($Script:TaskName)' has no principal; refusing to reuse it." }
    if ([string]$Task.Principal.UserId -ine $ExpectedUser) {
        throw "Scheduled task '$($Script:TaskName)' runs as '$($Task.Principal.UserId)', not $ExpectedUser. Refusing to reuse it; unregister it after checking it."
    }
    if ([string]$Task.Principal.LogonType -ne 'Password' -or [string]$Task.Principal.RunLevel -ne 'Limited') {
        throw "Scheduled task '$($Script:TaskName)' must use Password logon and Limited run level; refusing to reuse it."
    }
    $Actions = @($Task.Actions)
    $ExpectedExe = Join-Path $Script:ProgramDir 'strata.exe'
    $ExpectedArguments = 'serve -c "' + $Script:ConfigPath + '"'
    if ($Actions.Count -ne 1) {
        throw "Scheduled task '$($Script:TaskName)' has $($Actions.Count) actions, not the one Strata action. Refusing to reuse it."
    }
    $Action = $Actions[0]
    if ([string]$Action.Execute -ine $ExpectedExe -or [string]$Action.Arguments -ne $ExpectedArguments -or
        [string]$Action.WorkingDirectory -ine $Script:StateRoot) {
        throw "Scheduled task '$($Script:TaskName)' does not run '$ExpectedExe' with '$ExpectedArguments' in '$($Script:StateRoot)'. Refusing to reuse it; unregister it after checking it."
    }
}

# Registers the scheduled task at startup under the dedicated low-rights account.
function Register-StrataTask {
    $Task = Get-ScheduledTask -TaskName $Script:TaskName -ErrorAction SilentlyContinue
    if ($Task) {
        Assert-StrataTaskMatches $Task
        return
    }
    $Plain = ''
    if ($Script:Plan.ContainsKey('ServicePlainPassword')) { $Plain = [string]$Script:Plan['ServicePlainPassword'] }
    if ($Plain -eq '') {
        throw "Local account $($Script:ServiceAccountName) exists without a registered Strata task. This installer will not reset an existing account's password. Remove the account if it is unused, or register the task manually and rerun."
    }
    # review: Task Scheduler stores StrataSvc's generated password; confirm boot logon rights and that a scheduled task is acceptable until Strata runs as a native service.
    $Action = New-ScheduledTaskAction -Execute (Join-Path $Script:ProgramDir 'strata.exe') `
        -Argument ('serve -c "' + $Script:ConfigPath + '"') -WorkingDirectory $Script:StateRoot
    $Trigger = New-ScheduledTaskTrigger -AtStartup
    $Principal = New-ScheduledTaskPrincipal -UserId ($env:COMPUTERNAME + '\' + $Script:ServiceAccountName) -LogonType Password -RunLevel Limited
    $Settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
        -StartWhenAvailable -MultipleInstances IgnoreNew -RestartCount 5 -RestartInterval (New-TimeSpan -Minutes 1) `
        -ExecutionTimeLimit (New-TimeSpan -Days 0)
    $Description = 'Runs the Strata server at startup under a dedicated low-rights account.'
    try {
        Register-ScheduledTask -TaskName $Script:TaskName -Action $Action -Trigger $Trigger `
            -Principal $Principal -Settings $Settings -Description $Description -Password $Plain | Out-Null
    } finally {
        $Script:Plan.Remove('ServicePlainPassword')
    }
    $Script:FreshServiceRegistered = $true
    Add-Change ("Registered scheduled task '{0}' at startup as {1}\{2} (limited rights)" -f $Script:TaskName, $env:COMPUTERNAME, $Script:ServiceAccountName)
}

# Stops the scheduled task and waits briefly for it to leave Running.
function Stop-StrataTask {
    $Task = Get-ScheduledTask -TaskName $Script:TaskName -ErrorAction SilentlyContinue
    if (-not $Task) { return }
    if ($Task.State -ne 'Running') { return }
    # review: Task Scheduler stops the process without Strata's console Ctrl+C/SIGTERM path; PostgreSQL rolls back an interrupted transaction.
    Stop-ScheduledTask -TaskName $Script:TaskName
    $Script:ServiceTouched = $true
    for ($Attempt = 0; $Attempt -lt 20; $Attempt++) {
        Start-Sleep -Milliseconds 500
        $Now = Get-ScheduledTask -TaskName $Script:TaskName -ErrorAction SilentlyContinue
        if (-not $Now -or $Now.State -ne 'Running') { return }
    }
    throw "The scheduled task '$($Script:TaskName)' did not stop."
}

# Starts the scheduled task and waits until it stays Running for a few seconds.
function Start-StrataTask {
    Start-ScheduledTask -TaskName $Script:TaskName
    $Script:ServiceTouched = $true
    $SeenRunning = $false
    for ($Attempt = 0; $Attempt -lt 40; $Attempt++) {
        Start-Sleep -Milliseconds 500
        $Task = Get-ScheduledTask -TaskName $Script:TaskName -ErrorAction Stop
        if ($Task.State -eq 'Running') {
            $SeenRunning = $true
            break
        }
        $Info = Get-ScheduledTaskInfo -TaskName $Script:TaskName
        if ($Info.LastTaskResult -ne 267009 -and $Info.LastTaskResult -ne 0 -and $SeenRunning) {
            throw ("Scheduled task ended with code {0}." -f $Info.LastTaskResult)
        }
    }
    if (-not $SeenRunning) {
        $Info = Get-ScheduledTaskInfo -TaskName $Script:TaskName
        throw ("Scheduled task did not enter Running (last result {0})." -f $Info.LastTaskResult)
    }
    Start-Sleep -Seconds 4
    $Again = Get-ScheduledTask -TaskName $Script:TaskName -ErrorAction Stop
    $Info2 = Get-ScheduledTaskInfo -TaskName $Script:TaskName
    if ($Again.State -ne 'Running') {
        throw ("Scheduled task exited shortly after starting (last result {0})." -f $Info2.LastTaskResult)
    }
}

# Copies the release into a fresh staging folder beside the active program.
function Copy-ReleaseToStaging {
    $Layout = $Script:Plan['ReleaseLayout']
    $Source = [string]$Layout.Root
    $Stamp = [DateTime]::UtcNow.ToString('yyyyMMddHHmmss')
    $Stage = Join-Path $Script:ProgramParent ('program.new.' + $Stamp + '.' + [Guid]::NewGuid().ToString('N').Substring(0, 6))
    if (-not [IO.Directory]::Exists($Script:ProgramParent)) {
        [IO.Directory]::CreateDirectory($Script:ProgramParent) | Out-Null
        Add-Change ("Created folder {0}" -f $Script:ProgramParent)
    }
    Assert-AdminOnlyDirectory $Script:ProgramParent 'The Strata program folder'
    foreach ($Stale in @([IO.Directory]::GetDirectories($Script:ProgramParent, 'program.new.*')) +
                        @([IO.Directory]::GetDirectories($Script:ProgramParent, 'program.failed.*'))) {
        Remove-ProgramCopy $Stale
        Add-Change ("Removed stale program folder {0}" -f $Stale)
    }
    [IO.Directory]::CreateDirectory($Stage) | Out-Null
    Assert-AdminOnlyDirectory $Stage 'The staged Strata program folder'
    $Script:StagedProgram = $Stage
    foreach ($Entry in @($Layout.Files)) {
        $Relative = [string]$Entry.Relative
        $Expected = ([string]$Layout.Hashes[$Relative.ToLowerInvariant()])
        $Dest = Join-Path $Stage ($Relative.Replace('/', '\'))
        $DestDir = Split-Path -Parent $Dest
        if (-not [IO.Directory]::Exists($DestDir)) { [IO.Directory]::CreateDirectory($DestDir) | Out-Null }
        $InStream = [IO.File]::Open([string]$Entry.FullName, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
        try {
            if ((Get-StreamSha256 $InStream) -cne $Expected) {
                throw "Release file $Relative changed after its hash was checked."
            }
            $OutStream = [IO.File]::Open($Dest, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
            try { $InStream.CopyTo($OutStream) } finally { $OutStream.Dispose() }
            $InStream.Position = 0
        } finally {
            $InStream.Dispose()
        }
        if ((Get-FileSha256 -Path $Dest) -cne $Expected) {
            throw "Staged release file $Relative does not match its SHA-256."
        }
    }
    Add-Change ("Staged Strata release from {0} at {1}" -f $Source, $Stage)
}

# Builds settings lines for a fresh file or replaces managed keys in an existing one,
# leaving comments and settings owned by the administrator alone.
function Build-ConfigText {
    param([string]$OldText, [hashtable]$Values, [string]$NewLine)
    # review: update preserves comments, other sections and settings this installer does not own; admin_passwd is changed only by Strata itself.
    $Managed = New-Object 'System.Collections.Generic.List[string]'
    foreach ($Key in $Script:ConfigKeys) { $Managed.Add($Key) }
    $RedisKeys = @('redis_url', 'redis_user', 'redis_password', 'redis_ca_file')
    $RedisUsed = ($Values.ContainsKey('redis_url') -and [string]$Values['redis_url'] -ne '')
    if ($RedisUsed) {
        foreach ($Key in $RedisKeys) {
            if (-not $Values.ContainsKey($Key)) { $Values[$Key] = '' }
        }
    }
    if ([string]::IsNullOrEmpty($OldText)) {
        $Lines = New-Object 'System.Collections.Generic.List[string]'
        $Lines.Add('# Strata server settings written by installer/install.ps1.')
        $Lines.Add('# Values are read by Strata.')
        $Lines.Add('[options]')
        foreach ($Key in $Managed) {
            if ($RedisKeys -contains $Key -and -not $RedisUsed) { continue }
            if ($Values.ContainsKey($Key)) {
                $Lines.Add($Key + ' = ' + [string]$Values[$Key])
            }
        }
        return (($Lines -join $NewLine) + $NewLine)
    }

    $OldLines = @($OldText -split "\r?\n")
    # Drop the empty artifact after a final newline; it is added back when the lines are joined.
    if ($OldLines.Count -gt 0 -and $OldLines[$OldLines.Count - 1] -eq '') {
        if ($OldLines.Count -eq 1) { $OldLines = @() } else { $OldLines = $OldLines[0..($OldLines.Count - 2)] }
    }
    $Out = New-Object 'System.Collections.Generic.List[string]'
    $Seen = @{}
    $OptionsIndex = -1
    $InOptions = $false
    for ($Index = 0; $Index -lt $OldLines.Count; $Index++) {
        $Line = $OldLines[$Index]
        $Trimmed = $Line.Trim()
        if ($Trimmed -match '^\[(.+)\]$') {
            $Out.Add($Line)
            $InOptions = ($Matches[1].Trim() -ieq 'options')
            if ($Matches[1].Trim() -ieq 'options' -and $OptionsIndex -lt 0) { $OptionsIndex = $Out.Count - 1 }
            continue
        }
        if ($InOptions -and $Trimmed -ne '' -and -not $Trimmed.StartsWith('#') -and -not $Trimmed.StartsWith(';') -and $Trimmed -match '^([^=:]+?)\s*[=:]\s*(.*)$') {
            $Key = $Matches[1].Trim().ToLowerInvariant()
            if ($RedisKeys -contains $Key) {
                if ($RedisUsed -and -not $Seen.ContainsKey($Key)) {
                    $Out.Add($Key + ' = ' + [string]$Values[$Key])
                    $Seen[$Key] = $true
                }
                continue
            }
            if ($Values.ContainsKey($Key) -and ($Script:ConfigKeys -contains $Key)) {
                if (-not $Seen.ContainsKey($Key)) {
                    $Out.Add($Key + ' = ' + [string]$Values[$Key])
                    $Seen[$Key] = $true
                }
                continue
            }
        }
        $Out.Add($Line)
    }
    if ($OptionsIndex -lt 0) {
        $Out.Add('[options]')
        $OptionsIndex = $Out.Count - 1
    }
    $InsertAt = $Out.Count
    for ($Index = $OptionsIndex + 1; $Index -lt $Out.Count; $Index++) {
        if ($Out[$Index].Trim() -match '^\[.+\]$') { $InsertAt = $Index; break }
    }
    $AddLines = New-Object 'System.Collections.Generic.List[string]'
    foreach ($Key in $Managed) {
        if (-not $Seen.ContainsKey($Key)) {
            if ($RedisKeys -contains $Key -and -not $RedisUsed) { continue }
            if ($Values.ContainsKey($Key)) {
                $AddLines.Add($Key + ' = ' + [string]$Values[$Key])
            }
        }
    }
    foreach ($Line in $AddLines) { $Out.Insert($InsertAt, $Line); $InsertAt++ }
    return (($Out -join $NewLine) + $NewLine)
}

# Ensures the config and state folders have the service account's access.
function Initialize-StateFolders {
    $Sid = $Script:ServiceAccountSid
    Ensure-ProtectedDirectory -Path $Script:StateRoot -Level 'read' -ServiceSid $Sid
    $DataDir = [string]$Script:Plan['Cfg']['data_dir']
    $FilesDir = [string]$Script:Plan['Cfg']['files_dir']
    $SecretsDir = [string]$Script:Plan['Cfg']['secrets_dir']
    Ensure-ProtectedDirectory -Path $DataDir -Level 'modify' -ServiceSid $Sid -Recurse
    if ($FilesDir -ne '' -and $FilesDir -ne $DataDir) {
        Ensure-ProtectedDirectory -Path $FilesDir -Level 'modify' -ServiceSid $Sid -Recurse
    }
    Ensure-ProtectedDirectory -Path $SecretsDir -Level 'modify' -ServiceSid $Sid -Recurse
}

# Sets the final config file's Windows access list.
function Protect-ConfigFile {
    param([string]$Path)
    # review: the config file's complete DACL grants only Administrators and the service account; SYSTEM gets no direct ACE here.
    Set-ExplicitAccessList -Path $Path -IsDirectory $false -Level 'read' -ServiceSid $Script:ServiceAccountSid -GrantSystem $false
}

# Refuses an executable that is not an administrators-owned, single-linked file inside an Administrators-only folder.
function Assert-AdminOnlyExecutable {
    param([string]$Exe, [string]$What)
    $Full = [IO.Path]::GetFullPath($Exe)
    if (-not [IO.File]::Exists($Full)) { throw "$What is missing: $Full" }
    if (Test-ReparsePoint $Full) { throw "$What cannot be a reparse point: $Full" }
    if ((Get-PathOwnerSid $Full) -ne $Script:AdministratorsSid) { throw "$What must be owned by Administrators: $Full" }
    Assert-SingleHardLink $Full
    Assert-AdminOnlyDirectory (Split-Path -Parent $Full) $What
}

# Writes the new configuration to a restricted temporary file and seals the master password.
function New-PreparedConfiguration {
    $OldText = ''
    $NewLine = "`r`n"
    if ($Script:ExistingConfig) {
        $OldText = [IO.File]::ReadAllText($Script:ConfigPath)
        if ($OldText -notmatch "`r`n" -and $OldText -match "`n") { $NewLine = "`n" }
    }
    $Values = @{}
    foreach ($Key in $Script:ConfigKeys) {
        $ExistingValue = Existing-Value $Key ''
        if ($ExistingValue -ne '') { $Values[$Key] = $ExistingValue }
    }
    if ($Script:ExistingAdminHash -ne '') { $Values['admin_passwd'] = $Script:ExistingAdminHash }
    if ($Script:Plan.ContainsKey('Cfg')) {
        foreach ($Key in $Script:Plan['Cfg'].Keys) { $Values[$Key] = [string]$Script:Plan['Cfg'][$Key] }
    }
    if ($Script:Plan.ContainsKey('DbHost')) {
        $Values['db_host'] = [string]$Script:Plan['DbHost']
        $Values['db_port'] = [string]$Script:Plan['DbPort']
        $Values['db_user'] = [string]$Script:Plan['DbUser']
        $Values['db_password'] = [string]$Script:Plan['DbPassword']
        $Values['db_sslmode'] = [string]$Script:Plan['DbSslMode']
        $Values['db_name'] = [string]$Script:Plan['DbName']
        $Values['dbfilter'] = [string]$Script:Plan['DbFilter']
        $Values['list_db'] = ConvertTo-ConfigBool $Script:Plan['ListDb']
    }
    if ($Script:Plan.ContainsKey('RedisUrl')) {
        $Values['redis_url'] = [string]$Script:Plan['RedisUrl']
        $Values['redis_user'] = [string]$Script:Plan['RedisUser']
        $Values['redis_password'] = [string]$Script:Plan['RedisPassword']
        $Values['redis_ca_file'] = [string]$Script:Plan['RedisCaFile']
    }
    if ($Script:ChangeAdmin -and $Script:ExistingAdminHash -ne '') { $Values['admin_passwd'] = $Script:ExistingAdminHash }
    if ($Script:ChangeAdmin -and $Script:ExistingAdminHash -eq '') { $Values.Remove('admin_passwd') }
    $Text = Build-ConfigText -OldText $OldText -Values $Values -NewLine $NewLine
    $Temp = Join-Path $Script:StateRoot ('strata.conf.new.' + [Guid]::NewGuid().ToString('N'))
    [IO.File]::WriteAllText($Temp, $Text, (New-Object Text.UTF8Encoding($false)))
    $Script:TemporaryConfig = $Temp
    Protect-ConfigFile $Temp
    if ($Script:ChangeAdmin) {
        $Exe = Join-Path $Script:ProgramDir 'strata.exe'
        if ($Script:Plan.ContainsKey('StagedExe')) { $Exe = [string]$Script:Plan['StagedExe'] }
        Assert-AdminOnlyExecutable $Exe 'Strata executable used by master-password'
        $Input = $Script:NewAdminPassword + "`n" + $Script:NewAdminPassword + "`n"
        $Sealed = Invoke-CapturedProcess -FilePath $Exe -Arguments @('master-password', '-c', $Temp) -StandardInput $Input
        if ($Sealed.ExitCode -ne 0) {
            throw ("strata master-password failed: {0}" -f (Hide-Secret ($Sealed.Err + ' ' + $Sealed.Out).Trim() $Script:NewAdminPassword))
        }
        Protect-ConfigFile $Temp
    }
    return $Temp
}

# Replaces the active program with the staged release, keeping the old directory for rollback.
function Switch-ProgramFiles {
    $Stage = $Script:StagedProgram
    if (-not $Stage -or -not [IO.Directory]::Exists($Stage)) { throw 'No staged Strata release is available.' }
    $Stamp = [DateTime]::UtcNow.ToString('yyyyMMddHHmmss') + '.' + [Guid]::NewGuid().ToString('N').Substring(0, 6)
    $Rollback = Join-Path $Script:ProgramParent ('program.rollback.' + $Stamp)
    $HadOld = [IO.Directory]::Exists($Script:ProgramDir)
    if ($HadOld) {
        Move-Item -LiteralPath $Script:ProgramDir -Destination $Rollback
        $Script:ProgramSwitch = @{ Rollback = $Rollback; Failed = '' }
        Add-Change ("Moved the active Strata program aside to {0}" -f $Rollback)
    } else {
        $Script:ProgramSwitch = @{ Rollback = ''; Failed = '' }
    }
    Move-Item -LiteralPath $Stage -Destination $Script:ProgramDir
    $Script:StagedProgram = ''
    Add-Change ("Activated Strata program at {0}" -f $Script:ProgramDir)
}

# Replaces the active configuration atomically, remembering the old text for rollback.
function Switch-Configuration {
    if (-not $Script:TemporaryConfig -or -not [IO.File]::Exists($Script:TemporaryConfig)) { throw 'Prepared configuration is missing.' }
    $Script:HadOldConfig = [IO.File]::Exists($Script:ConfigPath)
    if ($Script:HadOldConfig) {
        $Script:OldConfigText = [IO.File]::ReadAllText($Script:ConfigPath)
        Save-PreviousConfiguration
    }
    if ($Script:HadOldConfig) {
        [IO.File]::Replace($Script:TemporaryConfig, $Script:ConfigPath, [NullString]::Value)
    } else {
        [IO.File]::Move($Script:TemporaryConfig, $Script:ConfigPath)
    }
    $Script:ConfigApplied = $true
    Protect-ConfigFile $Script:ConfigPath
    $Script:TemporaryConfig = ''
    Add-Change ("Wrote Strata configuration at {0} (readable only by Administrators, SYSTEM and the service account)" -f $Script:ConfigPath)
}

# Keeps the configuration this update replaces as a protected strata.conf.previous copy.
function Save-PreviousConfiguration {
    $Previous = $Script:ConfigPath + '.previous'
    if ([IO.Directory]::Exists($Previous)) { throw "The previous configuration path is a folder: $Previous" }
    if ([IO.File]::Exists($Previous) -and (Test-ReparsePoint $Previous)) { throw "The previous configuration cannot be a reparse point: $Previous" }
    $Temp = Join-Path $Script:StateRoot ('strata.conf.previous.' + [Guid]::NewGuid().ToString('N'))
    try {
        [IO.File]::Copy($Script:ConfigPath, $Temp, $false)
        Protect-ConfigFile $Temp
        if ([IO.File]::Exists($Previous)) {
            [IO.File]::Replace($Temp, $Previous, [NullString]::Value)
        } else {
            [IO.File]::Move($Temp, $Previous)
        }
        Protect-ConfigFile $Previous
    } finally {
        if ([IO.File]::Exists($Temp)) { Remove-Item -LiteralPath $Temp -Force -ErrorAction SilentlyContinue }
    }
    Add-Change ("Kept the previous configuration at {0}" -f $Previous)
}

# Makes the scheduled task action for serving Strata with the active configuration.
function New-StrataServeTaskAction {
    return (New-ScheduledTaskAction -Execute (Join-Path $Script:ProgramDir 'strata.exe') `
        -Argument ('serve -c "' + $Script:ConfigPath + '"') -WorkingDirectory $Script:StateRoot)
}

# Restores the scheduled task's serving action after a temporary one-shot upgrade action.
function Restore-TemporaryTaskAction {
    if (-not $Script:TaskActionTemporary) { return $true }
    try {
        if ($null -ne $Script:TaskOriginalSettings) {
            Set-ScheduledTask -TaskName $Script:TaskName -Action (New-StrataServeTaskAction) -Settings $Script:TaskOriginalSettings | Out-Null
        } else {
            Set-ScheduledTask -TaskName $Script:TaskName -Action (New-StrataServeTaskAction) | Out-Null
        }
        $Script:TaskActionTemporary = $false
        $Script:TaskOriginalSettings = $null
        return $true
    } catch {
        Write-Warning ("Could not restore the Strata task's serving action: {0}. Set it back to strata.exe serve -c `"{1}`" before starting the service." -f $_.Exception.Message, $Script:ConfigPath)
        return $false
    }
}

# Runs the new binary once as StrataSvc through a temporary scheduled-task action, then restores the serving action.
function Invoke-ExplicitUpgrade {
    param([string]$Apps)
    if ($Apps -eq '') { return }
    $Exe = Join-Path $Script:ProgramDir 'strata.exe'
    if (-not [IO.File]::Exists($Exe)) { throw 'strata.exe is missing for --upgrade.' }
    $Task = Get-ScheduledTask -TaskName $Script:TaskName -ErrorAction SilentlyContinue
    if (-not $Task) { throw 'The Strata scheduled task is needed to run the upgrade as StrataSvc.' }
    Assert-StrataTaskMatches $Task
    $UpgradeAction = New-ScheduledTaskAction -Execute $Exe `
        -Argument ('prepare-database -c "' + $Script:ConfigPath + '" --upgrade ' + $Apps) -WorkingDirectory $Script:StateRoot
    $NoRestart = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
        -StartWhenAvailable -MultipleInstances IgnoreNew -RestartCount 0 -ExecutionTimeLimit (New-TimeSpan -Days 0)
    $Failure = $null
    $Restored = $true
    try {
        Set-ScheduledTask -TaskName $Script:TaskName -Action $UpgradeAction -Settings $NoRestart | Out-Null
        $Script:TaskActionTemporary = $true
        $Script:TaskOriginalSettings = $Task.Settings
        $Before = Get-ScheduledTaskInfo -TaskName $Script:TaskName
        $Script:MigrationMayHaveRun = $true
        Start-ScheduledTask -TaskName $Script:TaskName
        $Result = $null
        $Completed = $false
        for ($Attempt = 0; $Attempt -lt 1200; $Attempt++) {
            Start-Sleep -Milliseconds 500
            $Now = Get-ScheduledTask -TaskName $Script:TaskName -ErrorAction Stop
            if ($Now.State -eq 'Running') { continue }
            $Info = Get-ScheduledTaskInfo -TaskName $Script:TaskName
            if ($Info.LastRunTime -gt $Before.LastRunTime -or $Info.LastTaskResult -ne $Before.LastTaskResult) {
                $Result = [int]$Info.LastTaskResult
                $Completed = $true
                break
            }
        }
        if (-not $Completed) {
            Stop-ScheduledTask -TaskName $Script:TaskName -ErrorAction SilentlyContinue
            throw 'strata prepare-database --upgrade did not finish within ten minutes.'
        }
        if ($Result -ne 0) {
            throw ("strata prepare-database --upgrade failed with scheduled-task result {0}." -f $Result)
        }
        Add-Change ("Ran strata.exe prepare-database --upgrade as {0} for apps: {1}" -f $Script:ServiceAccountName, $Apps)
    } catch {
        $Failure = $_
    } finally {
        $Restored = Restore-TemporaryTaskAction
    }
    if (-not $Restored) { throw 'The Strata task action could not be restored after the upgrade.' }
    if ($null -ne $Failure) { throw $Failure }
}

# Returns the database settings this run will use, from the plan or the existing file.
function Get-PlanDatabaseSettings {
    $Cfg = @{}
    if ($Script:Plan.ContainsKey('Cfg')) { $Cfg = $Script:Plan['Cfg'] }
    $HostName = Existing-Value 'db_host' 'localhost'
    if ($Cfg.ContainsKey('db_host') -and [string]$Cfg['db_host'] -ne '') { $HostName = [string]$Cfg['db_host'] }
    $Port = Existing-Value 'db_port' '5432'
    if ($Cfg.ContainsKey('db_port') -and [string]$Cfg['db_port'] -ne '') { $Port = [string]$Cfg['db_port'] }
    $User = Existing-Value 'db_user' ''
    if ($Cfg.ContainsKey('db_user') -and [string]$Cfg['db_user'] -ne '') { $User = [string]$Cfg['db_user'] }
    $Password = Existing-Value 'db_password' ''
    if ($Cfg.ContainsKey('db_password') -and [string]$Cfg['db_password'] -ne '') { $Password = [string]$Cfg['db_password'] }
    $SslMode = Existing-Value 'db_sslmode' ''
    if ($Cfg.ContainsKey('db_sslmode') -and [string]$Cfg['db_sslmode'] -ne '') { $SslMode = [string]$Cfg['db_sslmode'] }
    $Name = Existing-Value 'db_name' ''
    if ($Cfg.ContainsKey('db_name') -and [string]$Cfg['db_name'] -ne '') { $Name = [string]$Cfg['db_name'] }
    $Filter = Existing-Value 'dbfilter' ''
    if ($Cfg.ContainsKey('dbfilter')) { $Filter = [string]$Cfg['dbfilter'] }
    if ($Script:Plan.ContainsKey('DbHost')) { $HostName = [string]$Script:Plan['DbHost'] }
    if ($Script:Plan.ContainsKey('DbPort')) { $Port = [string]$Script:Plan['DbPort'] }
    if ($Script:Plan.ContainsKey('DbUser')) { $User = [string]$Script:Plan['DbUser'] }
    if ($Script:Plan.ContainsKey('DbPassword')) { $Password = [string]$Script:Plan['DbPassword'] }
    if ($Script:Plan.ContainsKey('DbSslMode')) { $SslMode = [string]$Script:Plan['DbSslMode'] }
    if ($Script:Plan.ContainsKey('DbName')) { $Name = [string]$Script:Plan['DbName'] }
    if ($Script:Plan.ContainsKey('DbFilter')) { $Filter = [string]$Script:Plan['DbFilter'] }
    if ($SslMode -eq '') { $SslMode = Get-DefaultSslMode $HostName '' }
    return @{
        Host = $HostName; Port = $Port; User = $User; Password = $Password;
        SslMode = $SslMode; Name = $Name; Filter = $Filter
    }
}

# Refuses addons_path or client_dir that the active installation would use outside the administrators-only program folder.
function Assert-PlanMountFolders {
    $Addons = ''
    $Client = ''
    if ($Script:Plan.ContainsKey('Cfg')) {
        $Addons = [string]$Script:Plan['Cfg']['addons_path']
        $Client = [string]$Script:Plan['Cfg']['client_dir']
    }
    if ($Addons -eq '') { $Addons = Existing-Value 'addons_path' (Join-Path $Script:ProgramDir 'apps') }
    if ($Client -eq '') { $Client = Existing-Value 'client_dir' (Join-Path $Script:ProgramDir 'client') }
    Assert-AdminOnlyInsideProgram $Addons 'addons_path'
    Assert-AdminOnlyInsideProgram $Client 'client_dir'
}

# Takes a custom-format pg_dump of each affected database into an Administrators-only backup folder before an update.
function Backup-PostgresDatabases {
    $Settings = Get-PlanDatabaseSettings
    $HostName = [string]$Settings['Host']
    $Port = 0
    if (-not [int]::TryParse([string]$Settings['Port'], [ref]$Port) -or $Port -lt 1 -or $Port -gt 65535) { $Port = 5432 }
    $User = [string]$Settings['User']
    $Password = [string]$Settings['Password']
    $SslMode = [string]$Settings['SslMode']
    $DbName = [string]$Settings['Name']
    $Filter = [string]$Settings['Filter']
    if ($User -eq '' -or ($DbName -eq '' -and $Filter -eq '')) {
        Write-Warning 'No PostgreSQL database is configured for the existing installation; no backup was taken.'
        return
    }
    Assert-DatabaseName $User 'The Strata PostgreSQL user'
    if ($DbName -ne '') { Assert-DatabaseName $DbName 'db_name' }
    $Psql = Find-Psql
    if ($Psql -eq '') { throw 'psql.exe was not found in an Administrators-only folder; it and pg_dump.exe are needed to back up the database before an update.' }
    $PgDump = Join-Path (Split-Path -Parent $Psql) 'pg_dump.exe'
    if (-not [IO.File]::Exists($PgDump)) { throw 'pg_dump.exe was not found beside psql.exe; the database backup required before an update cannot be taken.' }
    $Databases = New-Object 'System.Collections.Generic.List[string]'
    if ($Filter -eq '') {
        $Databases.Add($DbName)
    } else {
        $ListSql = "SELECT datname FROM pg_database WHERE datallowconn AND NOT datistemplate AND pg_get_userbyid(datdba) = " + (ConvertTo-SqlLiteral $User) + " ORDER BY datname;"
        $List = Invoke-Psql -Psql $Psql -HostName $HostName -Port $Port -User $User -Database 'postgres' -Sql $ListSql -Password $Password -SslMode $SslMode
        if ($List.ExitCode -ne 0) {
            throw ("Could not list databases for the required backup: {0}" -f (Hide-Secret $List.Err $Password).Trim())
        }
        foreach ($Line in @($List.Out -split "\r?\n")) {
            if ($Line.Trim() -ne '') { $Databases.Add($Line.Trim()) }
        }
    }
    if ($Databases.Count -eq 0) {
        throw "No database owned by $User was found to back up before the update; refusing to switch without a pg_dump -Fc backup."
    }
    if (-not [IO.Directory]::Exists($Script:BackupDir)) {
        [IO.Directory]::CreateDirectory($Script:BackupDir) | Out-Null
        Add-Change ("Created database backup folder {0}" -f $Script:BackupDir)
    }
    if (Test-ReparsePoint $Script:BackupDir) { throw "Refusing a reparse point backup folder: $($Script:BackupDir)" }
    if ((Get-PathOwnerSid $Script:BackupDir) -notin @($Script:AdministratorsSid, $Script:SystemSid)) {
        throw "The database backup folder is not owned by Administrators or SYSTEM: $($Script:BackupDir)"
    }
    Ensure-ProtectedDirectory -Path $Script:BackupDir -Level 'read' -ServiceSid ''
    foreach ($Database in $Databases) {
        $Stamp = [DateTime]::UtcNow.ToString('yyyyMMddHHmmss') + '-' + [Guid]::NewGuid().ToString('N').Substring(0, 6)
        $SafeName = ($Database -replace '[^A-Za-z0-9_.-]', '_')
        $Out = Join-Path $Script:BackupDir ('strata-' + $SafeName + '-' + $Stamp + '.dump')
        $Env = @{ PGCONNECT_TIMEOUT = '10'; PGSSLMODE = $SslMode }
        if ($Password -ne '') { $Env['PGPASSWORD'] = $Password }
        $Dump = Invoke-CapturedProcess -FilePath $PgDump -Environment $Env -Arguments @(
            '--no-password', '-Fc', ('--host=' + $HostName), ('--port=' + [string]$Port),
            ('--username=' + $User), ('--dbname=' + $Database), ('--file=' + $Out))
        if ($Dump.ExitCode -ne 0 -or -not [IO.File]::Exists($Out) -or (Get-Item -LiteralPath $Out).Length -le 0) {
            if ([IO.File]::Exists($Out)) { Remove-Item -LiteralPath $Out -Force -ErrorAction SilentlyContinue }
            $SafeError = Hide-Secret ($Dump.Err + ' ' + $Dump.Out).Trim() $Password
            throw ("Could not back up PostgreSQL database {0} with pg_dump -Fc: {1}" -f $Database, $SafeError)
        }
        Set-ExplicitAccessList -Path $Out -IsDirectory $false -Level 'read' -ServiceSid '' -GrantSystem $true
        $Script:BackupFiles.Add($Out)
        Add-Change ("Took PostgreSQL backup of database {0} with pg_dump -Fc at {1} (Administrators and SYSTEM only)" -f $Database, $Out)
        Write-Host ("PostgreSQL backup written to {0} (Administrators and SYSTEM only)" -f $Out)
    }
}

# Removes temporary files and rolls back incomplete switches when the run ends or is interrupted.
function Invoke-FinalCleanup {
    if (-not $Script:Committed -and -not $Script:RollbackDone -and $Script:TransactionStarted) {
        try { Invoke-RuntimeRollback } catch { Write-Warning ("Cleanup after interruption failed: {0}" -f $_.Exception.Message) }
    }
    if ($Script:TaskActionTemporary) { [void](Restore-TemporaryTaskAction) }
    if ($Script:StagedProgram -and (Test-Path -LiteralPath $Script:StagedProgram)) {
        Remove-Item -LiteralPath $Script:StagedProgram -Recurse -Force -ErrorAction SilentlyContinue
        $Script:StagedProgram = ''
    }
    if ($Script:TemporaryConfig -and (Test-Path -LiteralPath $Script:TemporaryConfig)) {
        Remove-Item -LiteralPath $Script:TemporaryConfig -Force -ErrorAction SilentlyContinue
        $Script:TemporaryConfig = ''
    }
    if ($Script:RestoreConfigPath -and (Test-Path -LiteralPath $Script:RestoreConfigPath)) {
        Remove-Item -LiteralPath $Script:RestoreConfigPath -Force -ErrorAction SilentlyContinue
        $Script:RestoreConfigPath = ''
    }
    if ($Script:Plan.ContainsKey('ServicePlainPassword')) { $Script:Plan.Remove('ServicePlainPassword') }
}

# Undoes the program/configuration switch and restores the old running task where possible.
function Invoke-RuntimeRollback {
    # review: rollback restores the previous program, config and task, but not PostgreSQL/Redis packages or role changes made earlier in the run.
    $RollbackFailed = $false
    if ($Script:TaskActionTemporary) {
        if (-not (Restore-TemporaryTaskAction)) { $RollbackFailed = $true }
    }
    if ($Script:ServiceTouched) {
        try {
            Stop-StrataTask
        } catch {
            Write-Warning ("Could not stop the task during rollback: {0}" -f $_.Exception.Message)
            $RollbackFailed = $true
        }
    }
    if ($Script:ConfigApplied) {
        try {
            if ($Script:HadOldConfig -and $null -ne $Script:OldConfigText) {
                $Restore = Join-Path $Script:StateRoot ('strata.conf.restore.' + [Guid]::NewGuid().ToString('N'))
                $Script:RestoreConfigPath = $Restore
                [IO.File]::WriteAllText($Restore, $Script:OldConfigText, (New-Object Text.UTF8Encoding($false)))
                Protect-ConfigFile $Restore
                [IO.File]::Replace($Restore, $Script:ConfigPath, [NullString]::Value)
                $Script:RestoreConfigPath = ''
                Protect-ConfigFile $Script:ConfigPath
                Write-Host 'Rolled back the configuration file.'
            } elseif (Test-Path -LiteralPath $Script:ConfigPath) {
                Remove-Item -LiteralPath $Script:ConfigPath -Force
                Write-Host 'Removed the new configuration file.'
            }
        } catch {
            Write-Warning ("Could not roll back configuration: {0}" -f $_.Exception.Message)
            $RollbackFailed = $true
        }
        $Script:ConfigApplied = $false
    }
    if ($Script:TemporaryConfig -and (Test-Path -LiteralPath $Script:TemporaryConfig)) {
        Remove-Item -LiteralPath $Script:TemporaryConfig -Force -ErrorAction SilentlyContinue
        $Script:TemporaryConfig = ''
    }
    if ($null -ne $Script:ProgramSwitch) {
        $Rollback = [string]$Script:ProgramSwitch['Rollback']
        try {
            if ([IO.Directory]::Exists($Script:ProgramDir)) {
                $Failed = Join-Path $Script:ProgramParent 'program.failed'
                if ([IO.File]::Exists($Failed)) { throw "The failed program path is not a folder: $Failed" }
                if ([IO.Directory]::Exists($Failed)) { Remove-ProgramCopy $Failed }
                Move-Item -LiteralPath $Script:ProgramDir -Destination $Failed
                $Script:ProgramSwitch['Failed'] = $Failed
                Write-Host ("Kept the failed new program at {0}" -f $Failed)
            }
            if ($Rollback -ne '' -and [IO.Directory]::Exists($Rollback)) {
                Move-Item -LiteralPath $Rollback -Destination $Script:ProgramDir
                Write-Host 'Restored the previous Strata program.'
            } elseif ($Rollback -ne '') {
                Write-Warning ("The previous program folder is missing: {0}" -f $Rollback)
                $RollbackFailed = $true
            }
        } catch {
            Write-Warning ("Could not roll back program files: {0}" -f $_.Exception.Message)
            $RollbackFailed = $true
        }
        $Script:ProgramSwitch = $null
    }
    if ($Script:FreshServiceRegistered -and -not $Script:ExistingService) {
        try {
            Unregister-ScheduledTask -TaskName $Script:TaskName -Confirm:$false -ErrorAction SilentlyContinue
            Write-Host 'Removed the newly registered scheduled task after the failed first start.'
        } catch {
            Write-Warning ("Could not remove the new scheduled task: {0}" -f $_.Exception.Message)
            $RollbackFailed = $true
        }
        $Script:FreshServiceRegistered = $false
    } elseif ($Script:ExistingService -and $Script:ServiceTouched) {
        if ($RollbackFailed) {
            Write-Warning 'Not restarting the previous task because rollback was incomplete.'
        } elseif ($Script:MigrationMayHaveRun) {
            Write-Warning ("The new version may already have migrated the database, so the old Strata version was NOT started. Restore the database from the backup before starting the old version. Backups: {0}" -f ((@($Script:BackupFiles)) -join ', '))
        } elseif ($Script:ServiceWasRunning) {
            try {
                Start-StrataTask
                Write-Host 'Restarted the previous Strata task.'
            } catch {
                Write-Warning ("Could not restart the previous task; inspect it manually: {0}" -f $_.Exception.Message)
            }
        } else {
            Write-Host 'Left the previous Strata task stopped, as it was before this run.'
        }
    }
    if ($Script:ServiceAccountCreated -and -not $Script:ExistingService) {
        $RemainingTask = Get-ScheduledTask -TaskName $Script:TaskName -ErrorAction SilentlyContinue
        if (-not $RemainingTask) {
            try {
                Remove-LocalUser -Name $Script:ServiceAccountName -ErrorAction Stop
                Add-Change ("Removed newly created local account {0} after the failed first install" -f $Script:ServiceAccountName)
                $Script:ServiceAccountCreated = $false
            } catch {
                Write-Warning ("Could not remove the newly created local account: {0}" -f $_.Exception.Message)
                $RollbackFailed = $true
            }
        }
    }
    if ($Script:MigrationMayHaveRun) {
        $BackupText = if (@($Script:BackupFiles).Count -gt 0) { (@($Script:BackupFiles) -join ', ') } else { '(none were taken)' }
        Write-Warning ("A database migration may have run. Backups: {0}" -f $BackupText)
    }
    if ($RollbackFailed) {
        Write-Warning 'ROLLBACK INCOMPLETE: repair the paths above manually before starting Strata.'
    }
    if ($Script:StagedProgram -and (Test-Path -LiteralPath $Script:StagedProgram)) {
        Remove-Item -LiteralPath $Script:StagedProgram -Recurse -Force -ErrorAction SilentlyContinue
        $Script:StagedProgram = ''
    }
    $Script:RollbackDone = $true
}

# Runs all approved changes.
function Invoke-ApplyPlan {
    $DoPostgres = [bool]$Script:Plan['DoPostgres']
    $DoRedis = [bool]$Script:Plan['DoRedis']
    $DoStrata = [bool]$Script:Plan['DoStrata']
    $DoConfig = [bool]$Script:Plan['DoConfig']
    $DoService = [bool]$Script:Plan['DoService']
    $ConfigDirty = [bool]$Script:ConfigDirty
    $RuntimeChange = ($DoStrata -or $ConfigDirty)
    Assert-PlanMountFolders
    $Script:TransactionStarted = $true

    if ($DoService -or $Script:ExistingService) {
        Ensure-ServiceAccount
        Ensure-ProtectedDirectory -Path $Script:StateRoot -Level 'read' -ServiceSid $Script:ServiceAccountSid
        if ([IO.File]::Exists($Script:ConfigPath)) { Protect-ConfigFile $Script:ConfigPath }
    }
    $CertificateConfiguration = @{
        certificate_key = (Existing-Value 'certificate_key' '')
        redis_ca_file = (Existing-Value 'redis_ca_file' '')
    }
    if ($Script:Plan.ContainsKey('Cfg')) {
        $CertificateConfiguration['certificate_key'] = [string]$Script:Plan['Cfg']['certificate_key']
        $CertificateConfiguration['redis_ca_file'] = [string]$Script:Plan['Cfg']['redis_ca_file']
    }
    Protect-CertificateFiles $CertificateConfiguration
    if ($DoPostgres) { Invoke-PostgresStep }
    if ($DoRedis) { Invoke-RedisStep }
    if ($DoStrata) {
        Copy-ReleaseToStaging
        $Script:Plan['StagedExe'] = Join-Path $Script:StagedProgram 'strata.exe'
    }
    if ($ConfigDirty) {
        if (-not $Script:Plan.ContainsKey('Cfg')) {
            # Database/Redis-only changes on an update: fill from the existing file.
            $Script:Plan['Cfg'] = @{}
            foreach ($Key in $Script:ConfigKeys) {
                $Script:Plan['Cfg'][$Key] = Existing-Value $Key ''
            }
            if ($Script:Plan['Cfg']['data_dir'] -eq '') { $Script:Plan['Cfg']['data_dir'] = Join-Path $Script:StateRoot 'data' }
            if ($Script:Plan['Cfg']['secrets_dir'] -eq '') { $Script:Plan['Cfg']['secrets_dir'] = Join-Path $Script:StateRoot 'secrets' }
        }
        Assert-SafeStateFolder ([string]$Script:Plan['Cfg']['data_dir']) 'data_dir'
        Assert-SafeStateFolder ([string]$Script:Plan['Cfg']['files_dir']) 'files_dir'
        Assert-SafeStateFolder ([string]$Script:Plan['Cfg']['secrets_dir']) 'secrets_dir'
        Assert-DistinctStateFolders ([string]$Script:Plan['Cfg']['data_dir']) ([string]$Script:Plan['Cfg']['files_dir']) ([string]$Script:Plan['Cfg']['secrets_dir'])
        Initialize-StateFolders
        [void](New-PreparedConfiguration)
    } elseif ($Script:ExistingConfig -and ($DoService -or $Script:ExistingService)) {
        # An earlier run may have skipped the service, leaving the config and state folders admin-only.
        $Script:Plan['Cfg'] = @{
            data_dir = Existing-Value 'data_dir' (Join-Path $Script:StateRoot 'data')
            files_dir = Existing-Value 'files_dir' ''
            secrets_dir = Existing-Value 'secrets_dir' (Join-Path $Script:StateRoot 'secrets')
        }
        Assert-SafeStateFolder ([string]$Script:Plan['Cfg']['data_dir']) 'data_dir'
        Assert-SafeStateFolder ([string]$Script:Plan['Cfg']['files_dir']) 'files_dir'
        Assert-SafeStateFolder ([string]$Script:Plan['Cfg']['secrets_dir']) 'secrets_dir'
        Assert-DistinctStateFolders ([string]$Script:Plan['Cfg']['data_dir']) ([string]$Script:Plan['Cfg']['files_dir']) ([string]$Script:Plan['Cfg']['secrets_dir'])
        Initialize-StateFolders
        if ([IO.File]::Exists($Script:ConfigPath)) { Protect-ConfigFile $Script:ConfigPath }
        Add-Change 'Refreshed folder and configuration access for the service account'
    }
    if ($Script:ExistingConfig -and ($DoStrata -or $DoService)) {
        Backup-PostgresDatabases
    }
    try {
        if ($Script:ExistingService -and $DoService) {
            Stop-StrataTask
            Add-Change ("Ensured scheduled task '{0}' is stopped for update" -f $Script:TaskName)
        }
        if ($DoStrata) { Switch-ProgramFiles }
        if ($ConfigDirty) { Switch-Configuration }
        if ($DoService -and -not $Script:ExistingService) { Register-StrataTask }
        if ($DoService) {
            Invoke-ExplicitUpgrade ([string]$Script:Plan['UpgradeApps'])
            if ($Script:ExistingService -and -not $Script:ServiceWasRunning) {
                Add-Change ("Left scheduled task '{0}' stopped, as it was before this run" -f $Script:TaskName)
            } else {
                if ($Script:ExistingConfig -or $Script:ExistingService) { $Script:MigrationMayHaveRun = $true }
                Start-StrataTask
                Add-Change ("Started scheduled task '{0}'" -f $Script:TaskName)
            }
        }
    } catch {
        Invoke-RuntimeRollback
        throw
    }
    $Script:Committed = $true

    if ($null -ne $Script:ProgramSwitch -and $Script:ProgramSwitch['Rollback'] -ne '') {
        $Rollback = [string]$Script:ProgramSwitch['Rollback']
        $Previous = $Script:ProgramDir + '.previous'
        if ([IO.Directory]::Exists($Previous)) {
            Remove-Item -LiteralPath $Previous -Recurse -Force
            Add-Change ("Removed older retained program copy {0}" -f $Previous)
        }
        Move-Item -LiteralPath $Rollback -Destination $Previous
        Add-Change ("Kept previous Strata program beside the active one at {0}" -f $Previous)
    }
    if (-not $DoService -and $ConfigDirty) {
        Add-Change 'Service was not started because step 5 was skipped'
    }
}

# ------------------------------ main ------------------------------

$ExitCode = 0
try {
try {
    Assert-Administrator
    Find-ExistingInstallation
    $Update = ($Script:ExistingConfig -or $Script:ExistingProgram -or $Script:ExistingService)
    Write-Host 'Strata installer for Windows'
    if ($Update) {
        Write-Host 'Existing installation found. Answers are offered again; existing files are only replaced after confirmation.'
    } else {
        Write-Host 'First installation on this computer.'
    }
    Write-Host ''

    Write-Host 'Step 1 - PostgreSQL (optional)'
    $DoPostgres = Read-YesNo 'Set up PostgreSQL now (install or provision role/database)?' (-not $Update)
    $Script:Plan['DoPostgres'] = $DoPostgres
    if ($DoPostgres) { Read-PostgresStep }

    Write-Host ''
    Write-Host 'Step 2 - Redis (optional)'
    $DoRedis = Read-YesNo 'Set up or change shared Redis settings?' $false
    $Script:Plan['DoRedis'] = $DoRedis
    if ($DoRedis) { Read-RedisStep }

    Write-Host ''
    Write-Host 'Step 3 - Strata program'
    $DoStrata = Read-YesNo 'Copy/replace Strata program files now?' $true
    $Script:Plan['DoStrata'] = $DoStrata
    if ($DoStrata) {
        $Source = $ReleaseDir
        if ($Source -eq '') {
            if ($Update) {
                $Source = Read-TextValue 'Built release folder (contains strata.exe, apps and client)' $Script:ProgramDir
            } else {
                $Source = Read-TextValue 'Built release folder (contains strata.exe, apps and client)' ''
            }
        }
        $Layout = Get-ReleaseLayout $Source
        $Script:Plan['ReleaseLayout'] = $Layout
    }

    Write-Host ''
    Write-Host 'Step 4 - Configuration'
    $DefaultReview = -not $Update
    $DoConfig = Read-YesNo 'Review or change configuration answers now?' $DefaultReview
    $Script:Plan['DoConfig'] = $DoConfig
    if ($DoConfig) {
        Read-ConfigurationStep
        $Script:ConfigDirty = $true
    } elseif ($DoPostgres -or $DoRedis) {
        if (-not $Script:ExistingConfig) {
            throw 'A configuration is needed before these answers can be written. Rerun and choose to review configuration answers.'
        }
        $Script:ConfigDirty = $true
    }

    if ($Update -and $DoStrata -and -not $DoConfig) {
        $ExpectedClient = Join-Path $Script:ProgramDir $Script:Plan['ReleaseLayout']['ClientRelative']
        $ExistingClient = Existing-Value 'client_dir' ''
        if ($ExistingClient -ne '' -and $ExistingClient.TrimEnd('\') -ine $ExpectedClient.TrimEnd('\')) {
            throw ("The new release's client folder is {0}, but the existing configuration names {1}. Rerun and choose to review configuration answers." -f $ExpectedClient, $ExistingClient)
        }
    }

    $RuntimeChange = ($DoStrata -or $Script:ConfigDirty)
    Write-Host ''
    Write-Host 'Step 5 - Service'
    $DoService = Read-YesNo 'Register and start/restart the Strata service now?' $true
    $Script:Plan['DoService'] = $DoService
    if ($Update -and $Script:ExistingService -and -not $DoService -and ($RuntimeChange -or $DoPostgres -or $DoRedis)) {
        Write-Host 'The service must be stopped to apply the answers above, so nothing was changed.'
        exit 0
    }
    if ($DoService) {
        $HaveProgram = $DoStrata -or $Script:ExistingProgram
        $HaveConfig = $Script:ConfigDirty -or $Script:ExistingConfig
        if (-not $HaveProgram -or -not $HaveConfig) {
            throw 'The service needs both the Strata program and a configuration. Enable those steps, or skip the service.'
        }
    }
    if (-not ($RuntimeChange -or $DoPostgres -or $DoRedis -or $DoService)) {
        Write-Host 'No changes requested.'
        exit 0
    }
    if ($Script:ConfigDirty -and $Script:ChangeAdmin) {
        $HasBinary = $DoStrata -or [IO.File]::Exists((Join-Path $Script:ProgramDir 'strata.exe'))
        if (-not $HasBinary) {
            throw 'Strata.exe is needed to seal the master password. Enable the program step (or install a program) and rerun.'
        }
    }

    $UpgradeApps = ''
    $IsManyDatabases = $false
    if ($Script:ExistingConfig -and (Existing-Value 'dbfilter') -ne '') { $IsManyDatabases = $true }
    if ($Script:Plan.ContainsKey('DbFilter')) { $IsManyDatabases = ([string]$Script:Plan['DbFilter'] -ne '') }
    if ($Script:Plan.ContainsKey('Cfg')) { $IsManyDatabases = ([string]$Script:Plan['Cfg']['dbfilter'] -ne '') }
    if ($Update -and $DoService -and -not $IsManyDatabases) {
        $UpgradeApps = Read-TextValue 'Apps whose data files to reload explicitly with --upgrade (comma-separated; blank = normal version migrations only)' '' -AllowEmpty
        if ($UpgradeApps -ne '' -and $UpgradeApps -notmatch '^[a-z_][a-z0-9_]*(,[a-z_][a-z0-9_]*)*$') {
            throw 'Upgrade app names must be lower-case names separated by commas.'
        }
    }
    $Script:Plan['UpgradeApps'] = $UpgradeApps

    Show-ConfirmedPlan
    Invoke-ApplyPlan
    Show-Changes
    exit 0
} catch {
    Write-Host ''
    Write-Error ("Installer stopped: {0}" -f $_.Exception.Message) -ErrorAction Continue
    Show-Changes
    $ExitCode = 1
}
} finally {
    Invoke-FinalCleanup
}
exit $ExitCode
