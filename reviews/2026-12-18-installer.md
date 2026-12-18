# The installer, read line by line before anyone runs it (2026-12-18)

DeepSeek's installer (branch `deepseek/f9ca30-installer-asks-for-redis-settings`: `installer/install.ps1`, 1,844 lines;
`installer/install.sh`, 1,719 lines) was read in full by two independent readings, one per script; Claude checked the
gravest claims against the code (S-W1 to S-W3, S-L1, S-L2: confirmed). It is not on `secure` or `main`, and must not be
used until the High and Medium findings below are fixed and read again. W = Windows, L = Linux.

Read again (Claude, 2026-12-18): every High and Medium finding is fixed in the code as asked; the second read found
N1-N5 (below), fixed since. One thing stays for the owner: the SHA-256 of the EDB installer file must be filled in at the
top of `install.ps1` from EDB's published file; until then the script refuses to install PostgreSQL (it can still use one
that is there). Nobody has run the installers yet: the first run is on a test machine.

## High

| # | What | State |
| --- | --- | --- |
| W1 | `C:\ProgramData\Strata` can be made by any user before the installer runs: a planted `strata.conf` (its `addons_path` loads that user's DLLs into the service), a planted `secrets\secrets.key` (the key that seals stored secrets is then known), hard links whose targets' access lists the recursive Set-Acl rewrites. Check the owner of the state folder and of all in it before reading anything; refuse a state folder it did not make on a first install; refuse files with several hard links; keep `addons_path` and `client_dir` in admin-only folders | Fixed (DeepSeek; read again by Claude) |
| W2 | PostgreSQL's installer is checked, then run again by name from `%TEMP%`, which the admin's own unelevated processes can write (swap between check and run: code as administrator). The publisher check is a substring match on "EnterpriseDB"; no version or hash pin; redirects are not checked. Download to a new admin-only folder, hold it open without sharing write through check and run, pin SHA-256s, match the signer exactly, refuse redirects | Fixed (DeepSeek; read again by Claude) |
| W3 | `CREATE ROLE ... PASSWORD '<plain>'` puts the app's database password in SQL text: PostgreSQL logs the whole statement when it fails (`log_min_error_statement`), and the admin connection is always `sslmode=prefer` (unencrypted and unauthenticated to a server elsewhere). The redaction misses a password holding `'`. Send a SCRAM-SHA-256 verifier made on this side; use the chosen sslmode, `verify-full` by default for another computer | Fixed (DeepSeek; read again by Claude) |
| L1 | Passwords in `ps`: `env ... PGPASSWORD=<secret> psql` gives the PostgreSQL administrator's and the app's password to `env` as arguments (`/proc/<pid>/cmdline`). Export them in a subshell and `exec` psql, or use a 0600 `PGPASSFILE` from mktemp. The README's "not their command lines" is wrong | Fixed (DeepSeek; read again by Claude) |
| L2 | Every update that replaces the program ends with `n: unbound variable` and exit 1 after the switch (`-n` inside `(( ))`): the admin is told it failed while the new version runs; `program.rollback.*` folders pile up | Fixed (DeepSeek; read again by Claude) |
| L3 | Symlink race to root: folders are checked with `realpath -m`, then much later `chown`/`chmod` follow a symlink at the top folder; `files_dir` (default under `data_dir`, which `strata` writes) can be swapped while `chown -R` runs over the data folder. Only take folders whose parent is root's, `chown -h`, refuse `-L` right before acting, no `chown -R` on every update | Fixed (DeepSeek; read again by Claude) |

## Medium

| # | What | State |
| --- | --- | --- |
| W4 | The superuser password is on the EDB installer's command line (event 4688, Sysmon, EDR, its own logs); a 1-character password is accepted. Install with a throwaway password, then `ALTER ROLE postgres PASSWORD '<SCRAM verifier>'` through stdin; at least 12 characters | Fixed (DeepSeek; read again by Claude) |
| W5 | The release folder is copied with `Copy-Item -Recurse`, which follows junctions: a junction in `client\` to `C:\ProgramData\Strata` copies `strata.conf` and `secrets.key` into Program Files and the folder served over HTTP. Refuse reparse points, require an admin-owned release, check a list of hashes | Fixed (DeepSeek; read again by Claude) |
| W6 | `strata.exe` (`prepare-database --upgrade`, `master-password`) runs as the elevated administrator and loads app DLLs from the unchecked `addons_path`. Check it (W1); run the upgrade as StrataSvc | Fixed (DeepSeek; read again by Claude) |
| W7 | libpq, libssl and libcrypto are not required beside `strata.exe`: Windows looks for them along PATH, where a user-writable folder plants a DLL into the service and the elevated runs. Refuse a release without them | Fixed (DeepSeek; read again by Claude) |
| W8 | An existing `StrataSvc` account is reused whatever its groups (an administrator one runs Strata as administrator) and its password is reset; an existing task "Strata Server" is reused without checking its action or account | Fixed (DeepSeek; read again by Claude) |
| W9 | Nothing limits a new PostgreSQL to this computer (EDB's installer is thought to set `listen_addresses='*'` and may open the firewall; check on a test install). Set `localhost`, check `pg_hba.conf` holds only loopback, report any firewall rule | Fixed (DeepSeek; read again by Claude) |
| W10, L5 | Ctrl+C, a closed window or a dropped SSH session during the switch leaves the service stopped, the program moved aside and `strata.conf.new.*` (all secrets) behind: cleanup in `finally` (W) and `trap ... INT TERM HUP` (L) | Fixed (DeepSeek; read again by Claude) |
| L4 | The "rollback" puts the old program back over a database the new one has already migrated, with no dump taken. Dump first, or do not start the old version once a migration may have run; at least say so | Fixed (DeepSeek; read again by Claude) |
| L6 | The admin connection is always `prefer`; the default `db_sslmode` for another host is `prefer` (as W3) | Fixed (DeepSeek; read again by Claude) |
| L7 | The default HTTPS mode of a network listener cannot start: `HOME=/var/lib/strata` is `root:strata 0750` and Strata keeps its own certificate under `$HOME/.local/share/strata`. Give the folder to `strata`, or a setting for it | Fixed (DeepSeek; read again by Claude) |
| L8 | psql's errors are read as answers (`2>&1`, first line): `could not change directory to "/root"` is taken for an existing role. `cd /`, keep stderr apart | Fixed (DeepSeek; read again by Claude) |
| L9 | The app password in PostgreSQL's log when `CREATE ROLE` fails (as W3); names such as `user`, `select`, `pg_x` pass the check and are not quoted | Fixed (DeepSeek; read again by Claude) |
| L10 | An existing user or group `strata` is taken as it is: every member of that group reads `strata.conf`. Require a system account with a nologin shell and a group with no other members | Fixed (DeepSeek; read again by Claude) |
| L11 | An existing role is accepted with CREATEROLE, REPLICATION, BYPASSRLS or membership of `pg_execute_server_program` and the like (both scripts: W16 too) | Fixed (DeepSeek; read again by Claude) |
| L12 | The new database is open to every role (`REVOKE CONNECT ... FROM PUBLIC`; on PostgreSQL 14 and older `REVOKE CREATE ON SCHEMA public FROM PUBLIC`) | Fixed (DeepSeek; read again by Claude) |
| L13 | systemd hardening: `ProtectSystem=strict` with `ReadWritePaths`, ProtectHome, PrivateDevices, ProtectKernel*, ProtectProc, RestrictNamespaces, RestrictAddressFamilies, SystemCallFilter; CAP_NET_BIND_SERVICE only when needed; the unit is never refreshed on update; a service stopped on purpose is started again | Fixed (DeepSeek; read again by Claude) |
| L14 | A Redis installed here has no password: local users can clear the shared wrong-login counts. An ACL user with a generated password, or a socket of group `strata` | Fixed (DeepSeek; read again by Claude) |
| L15 | The release's `strata master-password` runs as root from a folder that may be writable by a user, with no checksum (as W5, W6) | Fixed (DeepSeek; read again by Claude) |

## Low

| # | What | State |
| --- | --- | --- |
| W11, L16 | The list of environment variables cleared misses `PGHOSTADDR` (sends the admin login elsewhere), `PGSSL*`, `PGREQUIRESSL`, `PGGSSENCMODE`, `PGTARGETSESSIONATTRS`, `PGCHANNELBINDING`, `REDISCLI_AUTH`: clear every `PG*` | Fixed (DeepSeek, already by the High/Medium fixes): `Invoke-CapturedProcess` in `install.ps1` clears every `PG*`, `STRATA_*`, `AWS_*` and `REDISCLI_*` variable for each child; the clearing loop at the top of `install.sh` clears every `PG*`, `STRATA_*`, `AWS_*` and `REDISCLI_AUTH` variable |
| W12 | psql is taken from PATH first, and versions are sorted by their digits (9.6 above 16) | Fixed (DeepSeek, already by the High/Medium fixes): `Find-Psql` checks the default PostgreSQL folders first and only Administrators-only PATH entries after them; `Get-PostgresVersionSortKey` orders version parts numerically |
| W13 | The rights on the certificate key and CA files are not checked (readable by all users; unreadable by StrataSvc) | Fixed (DeepSeek): `Assert-PrivateKeyNotShared` refuses a private key readable by accounts other than Administrators, SYSTEM, TrustedInstaller and StrataSvc; `Grant-ServiceFileReadAccess` checks that StrataSvc can read the key and Redis CA file and adds a read right for StrataSvc when it is missing |
| W14 | `Quote-Argument('')` gives nothing: an empty argument disappears (no caller today) | Fixed (DeepSeek, already by the High/Medium fixes): `Quote-Argument` returns `""` for an empty argument |
| W15 | `db_sslmode` defaults to `prefer` for another computer (as W3) | Fixed (DeepSeek, already by the High/Medium fixes): `default_sslmode_for_host` and `Get-DefaultSslMode` default to `verify-full` for a non-loopback host |
| W16 | The role always gets CREATEDB, needed only with `dbfilter` or `list_db` | Fixed (DeepSeek, already by the High/Medium fixes): `invoke_postgres_step` and `Invoke-PostgresStep` add `CREATEDB` only when `dbfilter` or `list_db` needs it |
| W17 | `data_dir`, `files_dir`, `secrets_dir` forced under ProgramData; the access list of every stored file rewritten on every run | Fixed (DeepSeek) for the every-run ACL rewrite: `Ensure-ProtectedDirectory` checks `Test-ExplicitAccessList` and calls `Set-ExplicitAccessList` only on entries that lack the required owner/rules or inherited rules. Kept: state folders stay inside the installer-owned state root in this first version; allowing other paths needs a dedicated-path ownership check (`Assert-SafeStateFolder`, `validate_safe_state_folder`) |
| W18 | No copy of `strata.conf` kept after an update; every `# redis_url =` comment deleted; `program.failed.*` and `program.new.*` pile up; TLS 1.2 forced for the whole process | Fixed (DeepSeek): `Save-PreviousConfiguration` and `save_previous_configuration` keep a protected `strata.conf.previous`; `Build-ConfigText` and `build_config_file` preserve `# redis_url =` comments; staging and rollback remove stale `program.new.*`/`program.failed.*` copies (`Remove-ProgramCopy`, `remove_program_copy`) and keep one `program.failed`; `Invoke-PostgresStep` saves and restores `ServicePointManager.SecurityProtocol` around the download |
| L17 | No `umask 077` at the top; `secrets_dir` may sit inside `data_dir`; `chown -R` over the file store on every update; a 4-second liveness check; no summary before applying; two repeated blocks; the README's `dbfilter` default is not the script's | Fixed (DeepSeek): `show_plan_summary` prints the planned changes before the final confirmation; `record_connection_answers` and `confirm_new_secret` remove the two repeated blocks. Earlier High/Medium fixes already settled `umask 077` at the top, `validate_distinct_state_folders`, `initialize_state_folders` (top folders only), and `read_database_selection`/`Read-DatabaseSelection` defaulting `dbfilter` to `%d`. Kept: the four-second liveness check stays because there is no health endpoint to wait for and systemd keeps restarting on later failure |

Found sound in both: `Stop` / `set -Eeuo pipefail`, no `Invoke-Expression` or `eval`, exit codes checked, secrets read hidden
and never echoed, SQL names checked by pattern and quotes doubled, a dedicated unprivileged account for the service,
`strata.conf` readable only by the administrators and that account, files swapped only while the service is stopped,
only what the installer made deleted, unknown keys and comments of `strata.conf` kept, Redis addresses checked.

## Second read (2026-12-18)

| # | What | State |
| --- | --- | --- |
| N1 | `Test-AdminOnlyDirectory` missed write access through generic rights (`GenericWrite` 0x40000000, `GenericAll` 0x10000000) and inherit-only ACEs. Generic rights are mapped to specific rights and every Allow ACE, inherit-only included, is judged; any write right for a SID other than Administrators, SYSTEM or TrustedInstaller fails the check | Fixed (DeepSeek) |
| N2 | `New-RandomPassword` used a hand-written alphabet and modulo. It now takes 32 bytes from `RandomNumberGenerator`, encodes them as base64url and keeps the fixed `Aa1-` prefix that supplies the upper-case, lower-case, digit and symbol Windows local accounts require | Fixed (DeepSeek) |
| N3 | SCRAM-SHA-256 verifiers were made without SASLprep in both scripts. Both scripts now refuse any database password containing a character outside printable ASCII (0x21-0x7E) wherever a database password is entered, and guard verifier creation too | Fixed (DeepSeek) |
| N4 | `Invoke-WebRequest -MaximumRedirection 0` failed on EDB download redirects. `install.ps1` now follows at most five redirects by hand; each hop is HTTPS, carries no user information and goes to an enterprisedb.com or postgresql.org host or subdomain, and the download stays in the new Administrators-only folder. The pinned SHA-256 and exact signer still decide whether the file is run | Fixed (DeepSeek) |
| N5 | The Redis ACL user in `install.sh` had no channel rule, so PUBLISH and SUBSCRIBE failed on Redis 7. The user line now includes `&*`, and the post-restart check requires `PUBLISH strata-installer-check x` to answer an integer. `install.ps1` does not configure a Redis user | Fixed (DeepSeek) |
