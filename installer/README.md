# Strata installer (first version)

This folder contains two scripts that set up a Strata server on a fresh machine and update an existing one:

- `installer/install.ps1` for Windows (PowerShell 5.1, elevated)
- `installer/install.sh` for Debian and Ubuntu (bash, root, apt and systemd)

Both ask before every step and let each step be skipped. They also have a dry run that prints the plan without reading secrets, downloading, prompting, or changing anything. This is a first version for review: read the scripts and the **Safety notes** below before running either one as administrator. It has not been run against a real installation in this repository; see the task report for what was checked.

Nothing in this folder downloads an installer behind your back. Downloads happen only after you approve the step and confirm the final apply prompt. The Windows PostgreSQL installer is accepted only when its file name is in the SHA-256 table at the top of `install.ps1`, its hash matches, its Authenticode signature is valid, and its signer subject is exactly the expected EnterpriseDB subject. Redirects are followed by hand at most five times; each hop must be HTTPS without user information and go to `enterprisedb.com`, `postgresql.org` or one of their subdomains. The table starts with one clearly marked entry the owner must fill in. Linux packages come through apt from the distribution's signed repositories.

## Before running

1. Build the server and the web client.
2. Prepare a **release folder** to hand to the installer:

   ```
   release/
     strata.exe or strata     the built executable
     apps/                    built app libraries (*.dll or *.so)
     client/                  built web client, with index.html inside client/
                              or inside client/dist/
     *.dll or *.so*           runtime libraries beside the executable
     strata.sha256            SHA-256 list for every copied file
   ```

   `strata.sha256` is required in the release root and uses `sha256sum` format: one line per copied file,
   `<64 hexadecimal digits>  <relative path>` (a space then `*` is also accepted). Paths use `/` and must not contain `.` or `..` segments. Every file that will be copied must be listed and no other file may be listed. The list must cover `strata.exe`/`strata`, every copied top-level DLL/`.so`, and every file under `apps/` and `client/`. Generate it from the release folder with the platform's `sha256sum` or `Get-FileHash`; for example on Linux run `find . -type f ! -name strata.sha256 -printf '%P\n' | sort | xargs sha256sum > strata.sha256`.

   On Windows, the release must be owned by Administrators and must contain no reparse points, junctions or hard links. It must have `libpq.dll`, a `libssl*.dll` and a `libcrypto*.dll` directly beside `strata.exe`; any other top-level `.dll` beside `strata.exe` is copied too. On Linux, the release and every path component from `/` to it must be owned by root and not writable by group or other, and must contain no symbolic links or hard-linked files; top-level `.so` and `.so.*` files are copied. Files other than the executable, those libraries, `apps/` and `client/`, plus the `strata.sha256` manifest itself, are ignored, so do not put configuration, data, certificates or secrets in a release folder.

   A typical build:

   ```
   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
   cmake --build build
   cd client && npm ci && npm run build && cd ..
   ```

   The built client is in `client/dist`. Either copy its contents to `release/client/`, or copy the folder as `release/client/dist/`; the installer detects both and sets `client_dir` to match. On Linux, `libpq` and OpenSSL 3.2+ must be installed on the machine (the PostgreSQL packages install `libpq`; OpenSSL is a system package), and `python3` with `hashlib` and `hmac` is required for the PostgreSQL SCRAM verifier and its self-check. On Windows, `libpq.dll`, `libssl*.dll` and `libcrypto*.dll` must be beside `strata.exe` in the release; they are not found through `PATH`.
3. Make a backup of anything you cannot lose. The default database name is `strata`; a new database is created empty and no optional app is installed in it by the installer (the built-in base app initialises when Strata opens it).
4. On Windows open **Windows PowerShell 5.1 as Administrator**. On Debian/Ubuntu open a shell and run with `sudo`.

### Run it

```
# Windows (elevated Windows PowerShell)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\installer\install.ps1 -ReleaseDir D:\strata-release

# Debian/Ubuntu
sudo bash installer/install.sh --release-dir /path/to/strata-release
```

On an update, omit `--release-dir` and the script asks for the release folder, offering the active program folder as the default. The default simply reinstalls the current executable if you press Enter.

### Dry run

```
# Windows PowerShell 5.1, elevated or not; no changes
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\installer\install.ps1 -WhatIf -ReleaseDir D:\strata-release

# Any bash host, including a checkout on Windows; no changes
bash installer/install.sh --dry-run --release-dir /path/to/strata-release
```

The dry run prints all six steps, validates the release layout, hash manifest and required runtime DLLs when a release is given, and reports whether an existing installation was found. It never prompts, reads configuration values, downloads, creates accounts or files, or calls `apt`, `systemctl` or Task Scheduler. `install.sh --dry-run` prints the Linux plan even on a non-Linux host; a real run refuses anything other than Debian/Ubuntu. A real run additionally checks release ownership and link rules; the dry run skips owner/mode checks so it can be used on a release checkout that is not yet root- or Administrator-owned.

## What the installer asks, in order

Each step asks whether to do it before asking for details. On a first install the defaults are: PostgreSQL setup **yes**, Redis **no**, Strata program **yes**, configuration **yes**, service **yes**. On an update the defaults are: re-check PostgreSQL **no**, change Redis **no**, replace the program **yes**, review configuration **no**, restart the service **yes**. `dbfilter` defaults to `%d` when serving many databases; `db_sslmode` reuses the existing value only when the host is unchanged, otherwise defaults to `prefer` for a loopback host and `verify-full` for another host. If a service existed but was stopped before the run, the installer refreshes its files/unit but leaves it stopped.

Skipping a step leaves what it would change alone. The scripts refuse combinations that cannot work: a new service needs both a program and a configuration; an update cannot safely replace files while leaving the running service on them. If PostgreSQL or Redis answers are changed on an update without reviewing the whole configuration, the new answers are merged into the existing [options]. Before applying, the Linux installer prints a summary of the planned changes and asks for the final confirmation.

The following sections say what each step asks, changes and how to undo it.

## 1. PostgreSQL (optional)

### What it asks

1. Whether to set up PostgreSQL now.
2. Whether to install a new local server or use an existing server.
3. If installing:
   - **Windows:** the HTTPS URL of the official EDB PostgreSQL installer, or the full path to an already downloaded official installer; the `postgres` superuser password (hidden, at least 12 characters, printable ASCII without spaces); the PostgreSQL port (default `5432`); the Strata role name (default `strata`) and its password (hidden, twice, at least 12 characters, printable ASCII without spaces); `db_sslmode` (default `prefer` for localhost); one database or many with `dbfilter`; `db_name` (default `strata`), `dbfilter` (default `%d`) and `list_db` (default `True`). The installer file name must have a pinned SHA-256 in the table at the top of `install.ps1`; the owner must fill that entry before the file can be used.
   - **Linux:** packages `postgresql` and `postgresql-client`; local port is fixed at `5432`; the Strata role name, password, SSL mode and database selection as above. No PostgreSQL superuser password is needed because local peer authentication is used.
4. If using an existing server: `db_host`, `db_port`, the PostgreSQL administrator user (default `postgres`) and its password (hidden), then the Strata role name/password, SSL mode and database selection. `psql` must already be installed: on Debian/Ubuntu install `postgresql-client` first if needed; on Windows it is found in an Administrators-only folder, preferring the default `PostgreSQL\<version>` folders with versions sorted numerically; a `PATH` entry is used only when its folder is Administrators-only.

Secrets (`db_password`, `PGPASSWORD`, the administrator password and the EDB superuser password) are read without echo and are never printed, logged or written to plain SQL text by the installer. Database passwords must hold only printable ASCII characters without spaces (0x21 to 0x7E); both scripts refuse other characters with a message, because PostgreSQL normalizes passwords with SASLprep before hashing and a verifier made from other characters would not match. The Windows EDB installer receives only a random throwaway superuser password on its command line; after installation the real `postgres` password is set by sending a locally computed SCRAM-SHA-256 verifier to `ALTER ROLE postgres PASSWORD` through `psql`'s standard input. On Linux, the local package's peer-authenticated `postgres` account needs no superuser password. Strata's database passwords are turned into SCRAM-SHA-256 verifiers (PBKDF2-HMAC-SHA-256, 4096 iterations, random 16-byte salt) before being put in `CREATE ROLE ... PASSWORD`; the verifier contains no plaintext password. On Windows, .NET `Rfc2898DeriveBytes` with SHA-256 and `HMACSHA256`/`SHA256` compute it; on Linux, `python3`'s `hashlib` and `hmac` do. Both scripts run an RFC 7677 example self-check (user `user`, password `pencil`, the RFC salt and 4096 iterations) at the start and refuse to continue unless `SCRAM-SHA-256$4096:W22ZaJ0SNY7soEsUEjb6gQ==$WG5d8oPm3OtcPnkdi4Uo7BkeZkBFzpcXkuLmtbsT4qY=:wfPLwcE6nTWhTAmQ7tl2KeoiWGPlZqQxSrmfPwDl2dU=` matches exactly.

On Linux, psql passwords are exported only inside a subshell that `exec`s `psql`; they are never arguments to `env` or any other process. `psql` runs from `/`, its stderr is kept in a temporary file apart from the answer on stdout, and inherited `PG*`, `REDISCLI_AUTH`, `STRATA_*` and AWS variables are cleared. On Windows, the child process environment is cleared of every `PG*` variable (including `PGHOSTADDR`, `PGSSL*`, `PGREQUIRESSL`, `PGGSSENCMODE`, `PGTARGETSESSIONATTRS` and `PGCHANNELBINDING`), `REDISCLI_AUTH`, `STRATA_*` and AWS credential variables before `PGPASSWORD`, `PGSSLMODE` and connection timeout are set for that child.

### What it does

- **Windows local install:** accepts only an HTTPS URL on `enterprisedb.com` or `postgresql.org` ending in `.exe`, or a local `.exe`. The file name must be in the SHA-256 table at the top of `install.ps1` and the file's hash must match. It is downloaded (following at most five manual HTTPS redirects, each without user information and to `enterprisedb.com`, `postgresql.org` or a subdomain) or copied into a new Administrators-only, SYSTEM-only-writable folder under `ProgramData` only after the final apply confirmation. The file is opened with `FileShare.Read` and that handle stays open through hash check, `Get-AuthenticodeSignature` check, exact signer subject comparison with `CN=EnterpriseDB Corporation, O=EnterpriseDB Corporation, L=Bedford, S=Massachusetts, C=US`, and the EDB run. EDB's official installer runs unattended (`--mode unattended`, server and command-line tools only, no pgAdmin or StackBuilder, requested port and superuser) with a random throwaway `--superpassword` only. The temporary download folder is removed afterwards. The installer creates and starts its own PostgreSQL Windows service. The installer then connects with the throwaway password, sets `listen_addresses = 'localhost'` with `ALTER SYSTEM`, restarts the PostgreSQL service, requires `pg_hba.conf` to contain only loopback `local`/`host` rules (no include files), reports any enabled inbound Windows Firewall rule matching PostgreSQL or its port, and sets the real `postgres` password using a local SCRAM-SHA-256 verifier through `psql` stdin.
- **Linux local install:** runs `apt-get update` and `apt-get install -y --no-install-recommends postgresql postgresql-client`, enables and starts `postgresql.service`, and waits for `pg_isready` on the local socket. The distribution package listens on localhost by default; the installer does not edit PostgreSQL's listener, authentication or firewall settings.
- **Role:** checks `pg_roles` and role memberships first. Names are checked by the existing lower-case pattern, refused when they start with `pg_`, and then quoted with double quotes in SQL. If the role does not exist it creates it with `LOGIN`, `NOSUPERUSER NOCREATEROLE NOREPLICATION NOBYPASSRLS`, `CREATEDB` only when `dbfilter` or `list_db` needs it, and `PASSWORD '<SCRAM-SHA-256 verifier>'`. If the role already exists with those exact required attributes (including `CREATEDB` only when needed) and no membership in a `pg_*` role or a superuser/CREATEROLE/CREATEDB/REPLICATION/BYPASSRLS role, it is left alone, including its password. Otherwise the installer stops and changes nothing about the role. It never resets an existing role's password.
- **Database:** only in single-database mode (`db_name`). If missing, it creates the database with the quoted owner `db_user` and UTF-8 encoding, then revokes `CONNECT ON DATABASE ... FROM PUBLIC` and `CREATE ON SCHEMA public FROM PUBLIC`, and makes the Strata role the public schema's owner so the application can still create its tables. If it already exists with another owner, the installer stops and changes nothing. In `dbfilter` mode no database is created; the database manager makes them later.
- **Verification:** connects once as the Strata role with the supplied password and chosen `db_sslmode`. Administrator connections also use the chosen `db_sslmode` (over the local Unix socket on Linux local installs); for a non-loopback host the default is `verify-full`. A failure stops before Strata's program is replaced.

The psql commands run as the current administrator (Windows) or as the local `postgres` operating-system account (Linux local install, via `runuser`). On Windows the installer sets the new server's `listen_addresses` to `localhost` and restarts it, checks `pg_hba.conf` and reports firewall rules; it does not edit `pg_hba.conf` or firewall rules. On Linux local install the distribution packages keep their localhost defaults and the installer does not edit listener, authentication or firewall settings.

### Undo

Use a PostgreSQL administrator, after backing up anything worth keeping:

```sql
DROP DATABASE strata;          -- only if you want its records removed
DROP ROLE strata;              -- only after no database depends on it
```

Substitute the actual `db_name`/`db_user` if you changed them. The role and database may be shared with other software; do not drop them unless you created them for Strata.

To remove a local server installed by this installer:

- **Windows:** uninstall PostgreSQL from **Settings > Apps** (or the EDB maintenance/uninstall program in its installation folder, run as administrator). Delete its Windows service through that uninstaller; the installer did not create it. The `postgres` superuser password you chose remains part of that PostgreSQL installation, so removing the server removes it too. If you want to remove the `listen_addresses` setting, remove it from `postgresql.auto.conf` in the data directory before starting the server again.
- **Linux:** `sudo systemctl disable --now postgresql`, then `sudo apt-get remove --purge postgresql postgresql-client` (add `postgresql-contrib` if you installed it yourself). `apt-get remove` keeps `/var/lib/postgresql`; `purge` may delete cluster data, so back it up first.

## 2. Redis (optional)

Redis is optional. When the servers of one Strata share a Redis, they use it for changes for open screens, new jobs and changed access, and for counts such as login attempts. Without it Strata still works; only other machines are slower to reach. The installer writes four settings under `[options]`:

- `redis_url`: `redis://host[:port][/database]` or `rediss://host[:port][/database]`. The port defaults to 6379 and the database to 0; the database must be 0 to 15. `redis://` is accepted only for this computer (`localhost`, `127.0.0.1` or `[::1]`); another computer must use `rediss://`. The address must not contain a user name or password.
- `redis_user`: the Redis ACL name Strata uses. It may stay empty.
- `redis_password`: that user's password, read hidden and never printed. It is written only to `strata.conf`, may stay empty for a server that needs no password supplied by you, and a new value is asked twice. When the installer installs Redis locally it generates this password and configures the matching Redis ACL user.
- `redis_ca_file`: a PEM file with who signed Redis's certificate, for an authority of your own; empty means the system's. When given it must be an absolute path to an existing file, and it is used with `rediss://`.

When Redis is not shared, all four settings are left out of a fresh `strata.conf`; on an update they are removed if present. Skipping the Redis step leaves existing Redis settings untouched.

### What it asks and does

- The Redis step first asks whether to set up or change shared Redis settings. If yes it asks whether the servers share a Redis. Answering No leaves the four settings out, or removes them on an update. Answering Yes asks for `redis_url`, `redis_user`, `redis_password` (hidden, Enter keeps an existing value, `-` clears it) and `redis_ca_file` (absolute path, blank for the system's). Existing values are offered as defaults. The rules above are checked before the configuration is written; a `redis://` address for another computer is refused with a message to use `rediss://`.
- **Linux:** inside the Redis step it also asks whether to install `redis-server` from the distribution packages. If yes and the servers share a Redis, it requires Redis 6 or newer, refuses to edit an existing `/etc/redis/redis.conf` that already defines users or another `aclfile`, generates a password, writes `/etc/redis/strata-users.acl` (root:redis `0640`) with `user default off` and `user strata on #<SHA-256 password hash> ~* &* +@all`, adds `aclfile /etc/redis/strata-users.acl` to `/etc/redis/redis.conf`, runs `systemctl enable redis-server` and `systemctl restart redis-server`, and checks the ACL user with `redis-cli` when it is available: `PING` must answer `PONG` and `PUBLISH strata-installer-check x` must answer an integer. It uses `redis_url=redis://127.0.0.1:6379/0`, `redis_user=strata`, the generated `redis_password`, and an empty `redis_ca_file`. If install was answered yes but sharing was answered no, Redis is not installed because the installer only installs a Redis it can protect for Strata.
- **Windows:** says clearly that Redis has no official Windows build, and that **Memurai** is a separately obtained commercial Redis-compatible server. This first version does **not** download or install Memurai or Redis; install either from its official vendor if wanted, or use a server elsewhere. If the servers share a Redis, it asks for the same four values and writes them as settings.

### Undo

- Rerun the installer, choose to set up or change shared Redis settings, and answer No to sharing; or edit the four `redis_*` lines out of `strata.conf`.
- **Linux:** if you installed it here, `sudo systemctl disable --now redis-server` and `sudo apt-get remove --purge redis-server`; also remove the `aclfile /etc/redis/strata-users.acl` line from `/etc/redis/redis.conf` and the `/etc/redis/strata-users.acl` file. Distribution upgrades may have started it before this installer; check whether other software uses it.
- **Windows:** if you installed Memurai separately, uninstall it through its own official uninstaller. This installer never installed it.

## 3. Strata program

### What it asks

Whether to copy/replace the program now, and for the release folder. A `-ReleaseDir` parameter (PowerShell) or `--release-dir` option (bash) supplies the folder on the command line. On an update the default is the active program folder, so Enter keeps the current executable; give a new release folder to update.

### What it does

The installer validates that the folder contains the executable (`strata.exe` on Windows, `strata` on Linux), an `apps/` directory, a `client/` directory with `index.html` either directly or in `client/dist/`, and a `strata.sha256` hash list covering exactly every copied file. It refuses reparse points, junctions and hard links; on Windows the release and all entries must be owned by Administrators and `libpq.dll`, a `libssl*.dll` and a `libcrypto*.dll` must be beside `strata.exe`; on Linux every path component from `/` to the release and all entries must be owned by root and not writable by group or other (dry runs skip only the owner/mode check). It verifies each file's SHA-256 against the list and copies only listed files, rechecking source and destination hashes and staged file type/link count, into a fresh staging folder beside the active program:

- Windows: `C:\Program Files\Strata\program.new.<timestamp>.<suffix>`
- Linux: `/opt/strata/program.new.<timestamp>.<suffix>`

It copies only the executable, top-level runtime DLLs (Windows) or `.so*` files (Linux), `apps/` and `client/` as listed in `strata.sha256`. It never copies `strata.conf`, data, certificates, secrets or unlisted files from the release. On Linux the staged tree is owned by `root:strata` (or `root:root` when no service account was made), readable and executable by the service but not writable by it. On Windows the staged tree inherits the Administrators-only program folder access; add-ons and the served client must stay inside that program folder.

The staging folder then becomes `program` only while the service is stopped. On an update the previous `program` is renamed to `program.rollback.<stamp>` first; the new copy is started and checked. Only after a successful start is the older `program.previous` removed and the rollback copy renamed to `program.previous`. The old copy is therefore beside the new one until the new one has started. The old copy is retained after success for manual rollback. Leftover `program.new.*` and older timestamped `program.failed.*` copies are removed the next time the program is copied; a failed new copy is kept as the single `program.failed` folder and replaced on the next failure.

The configuration and data/files folders are not copied, replaced or deleted by this step. If the new release uses a different client layout (`client/` versus `client/dist/`) and you did not review configuration, the installer stops and asks you to rerun and review `client_dir`.

### Undo

Stop the service first (see section 5). If `program.previous` exists, restore it:

```powershell
# Windows, elevated
Rename-Item 'C:\Program Files\Strata\program' 'program.current'
Rename-Item 'C:\Program Files\Strata\program.previous' 'program'
```

```bash
# Debian/Ubuntu
sudo mv /opt/strata/program /opt/strata/program.current
sudo mv /opt/strata/program.previous /opt/strata/program
```

Then start the service again. To remove Strata's program entirely, stop and remove the service (section 5), then delete `C:\Program Files\Strata` or `/opt/strata`. Leftover `program.rollback.*`, `program.previous` and `program.failed` folders are copies of the program and can be deleted once you no longer need rollback or diagnosis.

## 4. The whole configuration

The installer writes `C:\ProgramData\Strata\strata.conf` on Windows or `/etc/strata/strata.conf` on Linux. It is an Odoo-style INI file with an `[options]` section. Every active setting below is one Strata reads in `src/server/ServerSettings.cpp`.

### Settings and defaults

| Setting | Default shown / rule |
| --- | --- |
| `db_host` | Existing value, else `localhost` |
| `db_port` | Existing value, else `5432` |
| `db_user` | Existing value, else `strata`; lower-case PostgreSQL name |
| `db_password` | Hidden. Existing value kept on Enter; a new/changed value is asked twice and must be at least 12 characters |
| `db_sslmode` | Existing value when the host is unchanged, else `prefer` for a loopback host and `verify-full` for another host; one of `disable allow prefer require verify-ca verify-full`. Used for both application and administrator connections |
| `db_name` | Existing value, else `strata`; empty when `dbfilter` is used |
| `dbfilter` | Empty for one database; when serving many, existing value or `%d` |
| `list_db` | Existing value, else `True`; controls the database manager (mainly with `dbfilter`) |
| `redis_url` | Only when the servers share a Redis: `redis://` to this computer only or `rediss://` to another; database 0 to 15; no credentials in it |
| `redis_user` | Only with shared Redis: the Redis ACL user name; may stay empty |
| `redis_password` | Only with shared Redis: hidden. Existing value kept on Enter; `-` clears; a new value is asked twice; may stay empty |
| `redis_ca_file` | Only with shared Redis: absolute path to an existing PEM file for a private CA, readable by Strata; empty for the system's |
| `http_interface` | Existing value, else `127.0.0.1` |
| `http_port` | Existing value, else `8700` |
| `https` | Derived from the HTTPS mode: `False` for plain loopback HTTP, `True` with Strata's own certificate, a provided certificate or ACME |
| `certificate` | Empty unless HTTPS mode is `certificate`; full path to a PEM certificate |
| `certificate_key` | Empty unless HTTPS mode is `certificate`; full path to its private key; both files must exist. On Windows the key must not grant access to any account other than Administrators, SYSTEM, TrustedInstaller or `StrataSvc`; the installer gives `StrataSvc` read access when the key or Redis CA file does not already allow it |
| `acme_directory` | Empty unless HTTPS mode is `acme`; default `https://acme-v02.api.letsencrypt.org/directory` |
| `acme_names` | Empty unless ACME; comma-separated internet names; required for ACME |
| `acme_email` | Empty unless ACME; may stay empty |
| `acme_agree_terms` | Empty unless ACME; an `https://` terms URL you explicitly type after reading and agreeing |
| `data_dir` | Windows `C:\ProgramData\Strata\data`; Linux `/var/lib/strata/data`; full path |
| `files_dir` | Existing value, else Linux `/var/lib/strata/files/<db_name>` (root-owned parent, service-owned leaf); Windows `<data_dir>\filestore\<db_name>`; forced empty with `dbfilter`; full path, or `-` to let Strata derive it |
| `secrets_dir` | Windows `C:\ProgramData\Strata\secrets`; Linux `/var/lib/strata/secrets`; full path for the key that seals stored secrets |
| `addons_path` | Existing value, else `<program folder>/apps`; must be inside the Administrators-only (Windows) or root-owned non-writable (Linux) program folder |
| `client_dir` | Existing value, else the built client folder in the new/current program: `<program>/client` or `<program>/client/dist`; must be inside the same protected program folder |
| `admin_passwd` | Not written in plain text. Sealed by `strata master-password -c <configuration>`; on an update the existing sealed value is kept unless you choose to change it |
| `limit_time_real` | Existing value, else `120`; whole number `0` to `86400` |
| `limit_memory_mb` | Existing value, else `0`; whole number `0` to `1048576` |
| `max_cron_threads` | Existing value, else `2`; whole number `0` to `64` |
| `sentry_dsn` | Hidden, optional, empty if not set; Enter keeps existing, `-` clears |
| `monitor_url` | Existing value, else empty (disabled) |
| `monitor_key` | Hidden, empty if no URL; otherwise required, 32–512 printable ASCII characters without spaces |
| `monitor_name` | Empty if no URL; otherwise optional, 1–64 letters/digits/dots/underscores/hyphens |

The four `redis_*` lines are written only when the servers share a Redis; otherwise they are absent from a fresh file and removed from an updated one. `dbfilter` replaces `db_name` for serving many databases. `files_dir` cannot be combined with `dbfilter`; Strata refuses that combination, so the installer leaves it blank. `acme` cannot be combined with `dbfilter`, and ACME requires a non-loopback `http_interface` because the certificate authority must reach the challenge port. A non-loopback listener is always encrypted by Strata even if `https` is false, so the installer asks again and offers `own`, `certificate` or `acme` instead of plain HTTP for such listeners. `secrets_dir` must be separate from `data_dir` and `files_dir`, and neither may be inside the other. On Linux every existing parent folder between the state root and a configured `data_dir`, `files_dir` or `secrets_dir` must be owned by root and not writable by group or other; the installer creates missing parents that way instead of recursively taking over a service-writable tree.

### How it is written

- **Fresh install:** writes a short header, `[options]`, and every setting above; the four `redis_*` settings are written only when the servers share a Redis. `admin_passwd` is added only by `strata master-password`; the installer never calculates or writes the plain password into the file.
- **Update:** reads the existing file and updates only the settings listed above. Other comments, settings not owned by the installer, other sections and line endings are preserved. Missing managed settings are added under `[options]`. The four `redis_*` settings are updated when sharing is configured, removed when sharing is answered No on the Redis step, and left untouched when that step is skipped. To keep a setting you added by hand, it is left in place because Strata ignores names it does not know. The replaced configuration is kept as `strata.conf.previous` beside it with the same restricted access list or mode, overwritten on the next successful configuration update.
- **Master password:** the installer asks for a new master password hidden twice (at least 12 characters, printable ASCII without spaces) on a first install, and asks whether to change it on an update. It writes a restricted temporary configuration, then feeds the two hidden lines to `strata.exe master-password -c <temporary file>` (or `strata` on Linux). Strata hashes/seals the password itself, inserts or replaces `admin_passwd`, and the installer moves the file into place. The password is never in the configuration, output or log. `strata master-password` does **not** require a running server; it does require the `strata` executable and an existing configuration file, both of which the installer supplies. The release and program folder have already been checked for ownership, links and hashes, `addons_path`/`client_dir` were checked to be inside the protected program folder, and on a config-only update the existing `strata`/`strata.exe` is checked to be a single-linked, administrator/root-owned, non-group/other-writable executable under a protected program path before it is run as root/administrator.
- **Secrets:** `db_password`, `redis_password`, `admin_passwd`, `monitor_key`, `sentry_dsn`, PostgreSQL administrator passwords, the generated Redis password and the Windows service account's generated password are never printed. `db_password`, `redis_password`, `sentry_dsn`, `monitor_key` and passwords are read hidden; PostgreSQL passwords are turned into SCRAM verifiers or passed to child tools only through a child environment or standard input, never on a command line (the Windows EDB installer receives only a random throwaway superuser password on its command line). `redis_password` is written into `strata.conf`; when the installer installs Redis itself, only its SHA-256 hash is kept in the root:redis Redis ACL file. Temporary configuration files are removed on failure and in `finally`/signal cleanup; a database backup taken before an update is kept deliberately in the protected backup folder described under updates.
- **Access:** see section 5 for the exact Windows ACLs and Linux modes. In this first version `data_dir`, `files_dir` and `secrets_dir` must be dedicated folders inside the Strata state folder (`C:\ProgramData\Strata` or `/var/lib/strata`). Symlinks/reparse points and hard-linked files are refused; the installer will not recursively change ownership or ACLs of arbitrary system directories. On Linux stored data, files and keys are not recursively chowned or chmodded on update; only the top state folders are adjusted, and each top folder must have a root-owned, non-group/other-writable parent. On Windows the state folder, every entry in it, the release and its entries are checked for trusted ownership, reparse points and single hard links before anything is read; a pre-existing state folder without the installer's marker is refused on a first install. `secrets_dir` must be distinct from `data_dir` and `files_dir` and not nested with either.
- **Path defaults:** if the default `secrets_dir` were omitted, Strata would try to put its secrets key under the service account's home. The installer sets `secrets_dir` explicitly so the key is kept in a protected service-owned folder and survives updates.

The installer does not set `s3_*`, `server_names`, `acme_http_port`, `acme_ca_file`, `sentry_ca_file`, `monitor_ca_file`, `pg_path` or other settings in the list above. Add those by hand if needed; updates preserve them. Configuration validation that depends on Strata's full rules happens when `master-password` reads the file or when the server starts. If the new server fails to start before a database migration may have run, the installer restores the previous configuration text and program; after a migration may have run it restores the files but does not start the old version over the database and tells you where the dump is.

### Undo

The installer keeps the configuration it replaces as `strata.conf.previous` (same protected access list or mode as `strata.conf`); each successful configuration update replaces that single previous copy.

```powershell
# Windows, elevated: protect the copy as carefully as the original
Copy-Item 'C:\ProgramData\Strata\strata.conf' 'C:\ProgramData\Strata\strata.conf.before'
```

```bash
# Debian/Ubuntu
sudo cp -a /etc/strata/strata.conf /etc/strata/strata.conf.before
```

To undo a successful change, restore such a copy and fix its restricted ACL/mode (or simply edit `strata.conf` and rerun the installer to review the answers). Changing a value back does not undo external changes made by earlier steps, such as a PostgreSQL role or installed packages. Deleting `strata.conf` removes the configuration; back it up first because it contains the sealed master password and the database password Strata needs.

## 5. The service

The service step asks whether to register and start/restart it. On a first install it needs a configuration and a program; on an update it stops the old service while files are switched and starts it again. If the service is skipped on a first install, no account or unit is made; the configuration is then readable only by administrators/root.

### Linux: systemd unit and own system user

Before reusing an existing `strata` group or user, requires a non-root system group (GID 1–999) with no other members (including no other user's primary group) and a non-root system user (UID 1–999) whose shell is one of `/usr/sbin/nologin`, `/sbin/nologin`, `/bin/false` or `/usr/bin/false`, whose primary group is `strata`, and whose supplementary groups are only `strata`. Creates only what is missing. Creates `/var/lib/strata/home` owned by `strata:strata` mode `0700` for Strata's own certificates, then writes `/etc/systemd/system/strata.service` (mode `0644`, root-owned) and runs `systemctl daemon-reload`. The unit is refreshed on every update and `systemctl enable strata.service` is run when it is first installed. The unit runs as `strata:strata`, with `WorkingDirectory=/var/lib/strata`, `HOME=/var/lib/strata/home`, and:

```
ExecStart=/opt/strata/program/strata serve -c /etc/strata/strata.conf
Restart=on-failure
RestartSec=5
UMask=0077
```

It also sets `NoNewPrivileges=true`, `PrivateTmp=true`, `PrivateDevices=true`, `ProtectHome=true`, `ProtectSystem=strict`, `ReadWritePaths=/var/lib/strata`, `ProtectKernelTunables=true`, `ProtectKernelModules=true`, `ProtectKernelLogs=true`, `ProtectControlGroups=true`, `ProtectProc=invisible`, `RestrictNamespaces=true`, `RestrictAddressFamilies=AF_UNIX AF_INET AF_INET6`, `RestrictSUIDSGID=true`, `LockPersonality=true`, `SystemCallFilter=@system-service`, `SystemCallArchitectures=native`. `AmbientCapabilities=CAP_NET_BIND_SERVICE` and `CapabilityBoundingSet=CAP_NET_BIND_SERVICE` are written only when `http_port` is below 1024 or ACME is enabled with `acme_http_port` (default 80) below 1024; otherwise `CapabilityBoundingSet=` is empty. `ProtectHome=true` hides `/home`, `/root` and `/run/user`, so put a provided certificate or key elsewhere, for example under `/etc/strata`. The unit is started and must stay active for at least four seconds; if a new version fails after a migration may have run, the old version is not started over the database and the backup path is reported. If the existing unit was stopped before the run, it is refreshed and left stopped. On older systemd releases that do not know `ProtectProc=invisible`, check `systemd-analyze verify` and the journal; full hardening needs systemd 247 or newer.

Linux access:

| Path | Owner:group / mode |
| --- | --- |
| `/opt/strata`, `/opt/strata/program` | `root:strata`, dirs `0750`, files read/executable for group, no write for group/other |
| `/etc/strata` | `root:strata` `0750` |
| `/etc/strata/strata.conf` | `root:strata` `0640` |
| `/var/lib/strata` | `root:strata` `0750` |
| `/var/lib/strata/home` | `strata:strata` `0700`, service-writable |
| `data_dir` default `/var/lib/strata/data` | `strata:strata` `0750`, service-writable |
| `files_dir` default `/var/lib/strata/files/<db>` | `strata:strata` `0750`, service-writable; its parent `/var/lib/strata/files` is `root:strata` `0750` |
| `secrets_dir` default `/var/lib/strata/secrets` | `strata:strata` `0700`, service-writable |

Only `root` and the `strata` group can read the configuration. `root` is the administrator on Debian/Ubuntu. Custom `data_dir`, `files_dir` or `secrets_dir` paths inside the state folder are created and given the same service ownership/modes at the top folder; existing contents are never recursively chowned or chmodded on update. Every existing parent folder on the custom path must be owned by root and not writable by group or other. `addons_path` and `client_dir` must be inside `/opt/strata/program` and root-owned, not group/other writable.

**Undo Linux:**

```bash
sudo systemctl disable --now strata.service
sudo rm -f /etc/systemd/system/strata.service
sudo systemctl daemon-reload
# Only if no other service uses the account:
sudo userdel strata
sudo groupdel strata
sudo rm -rf /opt/strata /etc/strata /var/lib/strata
```

Remove the last line only if you also want to delete data, files, the secrets key and configuration; back them up first. Removing the user/group is optional and only safe if this installer created them for Strata alone.

### Windows: scheduled task and a dedicated low-rights local account

`strata.exe` does **not** implement the Windows Service Control Manager entry points (`ServiceMain`/`StartServiceCtrlDispatcher`), so `sc.exe`/`New-Service` cannot run it directly. This first version uses no third-party wrapper and no unsupported service. It creates:

- local user `StrataSvc` with a generated high-entropy password (satisfies complexity, never printed or written by the script; Task Scheduler stores it as its logon credential), password never expires, user may not change password. The account is a normal local Users member; it is not added to Administrators. It is created only with this step;
- scheduled task `Strata Server`, triggered **At startup**, running whether the user is logged on or not (Task Scheduler Password logon, `RunLevel Limited`), with action `C:\Program Files\Strata\program\strata.exe serve -c C:\ProgramData\Strata\strata.conf` and working directory `C:\ProgramData\Strata`. Task Scheduler is configured to ignore overlapping starts, restart on failure up to five times a minute apart, start when available, and has no execution time limit.

An existing `StrataSvc` account is reused only when its description is still the installer's exact dedicated description, it is enabled, and it is a member of the local `Users` group only (no Administrators or other local group). An existing `Strata Server` task is reused only when its principal is `COMPUTERNAME\StrataSvc` with Password logon and Limited run level and its single action is exactly `strata.exe serve -c <configuration>` in the state folder; otherwise the installer stops and asks you to unregister or fix it. An existing account without a task is refused rather than having its password reset, because the installer does not know that credential; remove the unused account (if no task uses it) and rerun. On failure or handled interruption of a first install, the newly created task and account are removed.

The task is started and checked for `Running` after four seconds. If an existing task was stopped before the run, it is refreshed and left stopped. `Stop-ScheduledTask` stops the process without Strata's console Ctrl+C/SIGTERM handler; PostgreSQL rolls back an interrupted transaction. The Windows task writes no log file of its own: inspect Task Scheduler's Last Run Result and the Windows Event Log. This is a limitation of the first version. The explicit `--upgrade` runs as `StrataSvc` by temporarily replacing the task action with the one-shot `prepare-database` action, waiting for its result and restoring the serving action; it never needs the service account password.

Before reading anything in `C:\ProgramData\Strata`, the installer checks that the state folder is owned by Administrators or SYSTEM and that every entry beneath it is owned by Administrators, SYSTEM or the dedicated `StrataSvc` account, with no reparse point and no file having more than one hard link. A pre-existing state folder without the installer's `.installer-owned` marker is refused on a first install. Windows access lists of state folders/files are replaced as complete DACLs (inheritance removed and pre-existing explicit grants cleared, owner set to Administrators), leaving only these principals:

| Path | Administrators | SYSTEM | `StrataSvc` |
| --- | --- | --- | --- |
| `C:\ProgramData\Strata` (state/config folder, installer marker file) | Full | Full | Read/traverse on the state folder, inherited by new files; the marker is Administrators/SYSTEM only |
| Configured `data_dir`, `files_dir`, `secrets_dir` (defaults under `...\Strata`) | Full | Full | Modify (service-writable), recursively; existing entries are changed only when they do not already have these rules or inherit them from the protected parent |
| `...\strata.conf` | Full | — (no direct ACE) | Read |
| Update backups under `C:\ProgramData\Strata\backups` | Full | Full | None (Administrators/SYSTEM only) |

The program under `C:\Program Files\Strata` keeps the normal Program Files access list: local users may read/execute program binaries, but only administrators may write there. It contains no secrets. The program folder must remain Administrators-only writable, and `addons_path` and `client_dir` must be inside it. Existing folders with custom or non-default ACLs are replaced by the lists above; back up unusual setups first. The data/files/secrets folders are traversed recursively only inside the Strata state folder; reparse points and files with several hard links are refused before their access list is changed. Entries that already have the required rules, or inherit them from a protected parent, are left unchanged on later runs.

**Undo Windows (elevated PowerShell):**

```powershell
Stop-ScheduledTask -TaskName 'Strata Server' -ErrorAction SilentlyContinue
Unregister-ScheduledTask -TaskName 'Strata Server' -Confirm:$false -ErrorAction SilentlyContinue
Remove-LocalUser -Name 'StrataSvc' -ErrorAction SilentlyContinue
Remove-Item 'C:\Program Files\Strata' -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item 'C:\ProgramData\Strata' -Recurse -Force -ErrorAction SilentlyContinue
```

The last two lines delete the program, configuration, data, files and secrets key; back up what you need first. Remove the user only if no other task uses it. The scheduled task's generated password is not saved anywhere else.

## 6. Run again: updates, rollback and `--upgrade`

The scripts detect an existing installation by the fixed config path, program folder and service/task. They then offer answers again:

1. PostgreSQL setup/connection answers (default **no** on update);
2. shared Redis settings (default **no**);
3. replace the program (default **yes**; prompt for a release folder, default current program folder);
4. review configuration answers (default **no**; if yes all configuration settings are offered with the existing values as defaults, secrets show only “Enter keeps current”; Redis is asked in step 2);
5. restart/register the service (default **yes**).

If you change PostgreSQL/Redis answers without a full configuration review, those answers are merged into the existing managed settings. On a new install, the default answers build the configuration and install the service. Any step can be skipped. On an update with a running service, declining the service step while requesting file/config/database/Redis changes stops the run before any changes, because the files cannot be switched safely under the running service.

The update sequence is:

1. validate and stage the new program; build the new configuration temp file and seal a changed master password before touching the running service; check that `addons_path` and `client_dir` are inside the protected program folder and that any existing executable used for sealing is a protected single-linked root/Administrator-owned file;
2. take a `pg_dump -Fc` backup of the database(s) this update may migrate into a root-only / Administrators-and-SYSTEM-only folder and print where it was written: Linux `/var/backups/strata`, Windows `C:\ProgramData\Strata\backups`; if the configured database(s) exist but none can be dumped (including an empty `dbfilter` ownership query), stop before switching;
3. stop the old task/unit (if it was running);
4. switch program, then configuration, keeping the old program for rollback and the old configuration as `strata.conf.previous`; refresh the systemd unit on Linux;
5. on a single-database installation, optionally reload named apps' data files with `--upgrade` (as `StrataSvc` on Windows, as `strata` on Linux);
6. start the service if it is new or was running before, and check it is running (four-second liveness check); leave a service that was stopped before the run stopped;
7. if any of this fails, restore the old program and configuration (reporting clearly if restoration itself fails), remove a newly registered first-install service/account on Linux and Windows where applicable; if a database migration may have run, do not start the old version over the database and report the backup path; a failed new program copy is kept as `program.failed` for diagnosis;
8. after success retain the old program as `program.previous` and discard the older previous copy. The database dump is not deleted automatically.

### `--upgrade` and why the installer uses `prepare-database`

Normal version migrations run automatically whenever Strata opens a database (`strata serve` or `strata prepare-database`). The optional prompt “Apps whose data files to reload explicitly with `--upgrade`” runs only when you enter one or more installed app names; blank (the default) skips it. It is offered only for a single-database configuration, because Strata does not allow `--upgrade` with `dbfilter`.

`strata serve … --upgrade <apps>` does not exit after upgrading; it stays serving. To perform the explicit reload while the service is stopped, the installer runs Strata's internal one-shot command:

```
strata prepare-database -c <configuration> --upgrade <apps>
```

and feeds the empty JSON object it expects on standard input. This uses the same open/upgrade path as `serve --upgrade`, exits after the upgrade, and avoids starting and killing a temporary server. On Windows it runs through the scheduled task with a temporary `prepare-database` action under `StrataSvc` and restores the serving action in `finally`/rollback cleanup; on Linux it runs under the `strata` service account through `runuser`. It is marked `# review:` in both scripts because `prepare-database` is not in the user-facing help text. If Strata later provides a documented one-shot upgrade command, only that call needs to change.

### Rollback limits

Program, configuration and service registration changes are rolled back on a failed start as described. PostgreSQL packages/roles/databases, Redis packages, and other machine-level changes made earlier in the same run are **not** automatically undone; the final change list shows what was already done, and the sections above give the manual undo commands. If the new version may have migrated the database, the old version is not started; the `pg_dump -Fc` backup printed by the installer is the recovery point, and restoring it is a manual step. After success the installer keeps the old program copy and the replaced configuration as `strata.conf.previous`; older copies are overwritten. Cleanup runs in `finally` on Windows and in `ERR`/`INT`/`TERM`/`HUP` traps on Linux; a hard kill or closing the Windows console window cannot be guaranteed to run cleanup.

## Other Linux distributions

This first version runs only when `/etc/os-release` says `debian` or `ubuntu` and both `apt-get` and `systemctl` are present. It refuses other IDs before making changes. The parts that differ on another distribution are:

| Distribution family | Instead of `apt-get install postgresql postgresql-client` | Local PostgreSQL initialisation / service | Redis notes |
| --- | --- | --- | --- |
| Debian / Ubuntu (supported here) | `apt-get install -y --no-install-recommends postgresql postgresql-client` | package does `initdb`; unit `postgresql.service`; peer auth works through `runuser -u postgres -- psql` | `redis-server` unit from package |
| RHEL / Fedora / Rocky / AlmaLinux | enable the distribution or PGDG repository, then `dnf install -y postgresql-server postgresql-contrib postgresql` (package names vary by release) | `postgresql-setup --initdb` before starting `postgresql.service`; use `runuser -u postgres -- psql` for local administration | `dnf install redis`; unit `redis.service`; `firewalld` may need explicit opening for a non-loopback listener |
| Arch Linux | `pacman -S --needed postgresql` | package provides binaries only; run `initdb -D /var/lib/postgres/data` as the `postgres` user, then enable `postgresql.service`; `runuser -u postgres` with the right PATH | `pacman -S redis`; unit may be `redis.service` |
| openSUSE / SLES | `zypper install postgresql-server postgresql-contrib` | `postgresql-setup --initdb` (or `initdb`) then enable `postgresql.service` | `zypper install redis`; check the enabled unit name |

For PGDG on Debian/Ubuntu, use the PostgreSQL project's official apt instructions, verify the repository key fingerprint, and install the desired version before rerunning this installer with **existing server** answers. Do not replace apt with a `curl | sh` one-liner. The rest of the Linux script — the system user, unit contents, configuration paths, role SQL and service checks — is distribution-independent systemd/Linux. Until the package steps are adapted and reviewed, use another distribution's own packages and then configure Strata manually or adapt the two lines noted above in a reviewed change.

On any distribution, check that the firewall allows only the `http_interface`/`http_port` you chose; the installer does not change firewall rules. ACME needs port 80 reachable on the names in `acme_names` (the generated unit gets `CAP_NET_BIND_SERVICE` for a low HTTP port or ACME, and otherwise drops all capabilities). The Linux role/Redis steps also expect `python3` with its standard `hashlib` and `hmac` modules.

## Safety notes marked `# review:`

The scripts mark the places that need a judgement about safety. Search for `# review:` before approving a production run. They cover:

- the Windows EDB installer's random throwaway `--superpassword` on its process command line (the real superuser password is set later with a SCRAM verifier through psql stdin), the pinned SHA-256 file table the owner must fill, the allowed EDB domains, exact Authenticode signer subject and manual redirect chasing limited to five HTTPS hops on those domains without user information, the Administrators-only download folder and the open-without-write-sharing handle;
- replacing complete Windows DACLs (clearing inherited and pre-existing explicit grants), trusting only Administrators/SYSTEM/StrataSvc-owned state entries, refusing reparse points and hard links, requiring the installer's state marker on a first install, and tightening ownership/modes of Strata state, data, files, secrets and configuration;
- creating the Windows local account and having Task Scheduler store its generated credential; checking existing account groups and task principal/action; Task Scheduler's forced stop; using a temporary scheduled-task action to run the explicit upgrade as StrataSvc;
- creating the Linux system account/group (system IDs, nologin shell, no other members), the systemd hardening (`ProtectSystem=strict` with `ReadWritePaths`, `ProtectHome`, `ProtectProc`, namespaces/address families/syscall filter), refreshing the unit on update, leaving a deliberately stopped unit stopped, and granting `CAP_NET_BIND_SERVICE` only when a low port needs it;
- PostgreSQL provisioning SQL: SCRAM-SHA-256 verifiers made locally, quoted identifiers and refusing `pg_`, the conditional `CREATEDB` policy, role membership checks, revoking PUBLIC database/schema access on a new database, and leaving an existing role or database untouched when it is unsuitable;
- the Redis ACL configuration written when `redis-server` is installed here (root:redis ACL file, generated password, default user disabled, all channels allowed with `&*`, Redis 6+ required; editing `/etc/redis/redis.conf` only when it has no conflicting users/aclfile);
- the pre-update `pg_dump -Fc` backup into a root-only / Administrators-and-SYSTEM-only folder, and the rule not to start the old version after a migration may have run;
- preserving administrator-owned settings/comments in `strata.conf` while updating managed keys;
- using Strata's internal `prepare-database` for a one-shot explicit upgrade as the service account;
- running `strata master-password` as the elevated administrator/root only after the release, program folder and `addons_path`/`client_dir` checks (it must write the configuration file directly, so it is not run as the unprivileged service account);
- the rollback boundary: program/configuration/service registration are restored, package/role/database changes are not; after a possible migration the old version is left stopped; backups are not automatically restored or deleted.

## Known gaps in Strata for a cleaner installer

- No Windows Service Control Manager entry point; the scheduled task is a workaround, does not capture stdout/stderr, and stops without a graceful signal.
- No release-packaging/install target: the release folder must be staged by hand, with a `strata.sha256` manifest and (on Windows) the required libpq/libssl/libcrypto DLLs beside the executable.
- `strata serve --upgrade` has no one-shot exit; the internal `prepare-database --upgrade` is used and needs review as a supported installer interface.
- No built-in PostgreSQL provisioning command: this installer uses `psql` with SQL and administrator credentials, and requires `psql` for an existing server.
- The official EDB Windows installer accepts the PostgreSQL superuser password only as a command-line option in unattended mode. This installer gives it a random throwaway password only; a safer secret channel or an interactive mode would remove even that brief exposure.
- No official Windows Redis build; Memurai is separate and not automated here.
- A Windows scheduled-task account's self-signed TLS certificate still uses `LOCALAPPDATA` via Strata's `OwnCertificateFolder()`, separate from `secrets_dir`; this needs a real Windows run with a dedicated profile before relying on Strata's own certificate there. On Linux the service unit now sets `HOME=/var/lib/strata/home`, owned by the service account.
- `strata master-password` exists and works offline against a configuration file without a running server; it is used here. It requires the Strata executable and an existing writable configuration file.
