#!/usr/bin/env bash
# Installs or updates Strata on Debian/Ubuntu (apt and systemd), asking before each step.
# Run as root: sudo bash installer/install.sh [--dry-run] [--release-dir DIR]

set -Eeuo pipefail
umask 077

PROGRAM_PARENT=/opt/strata
PROGRAM_DIR=/opt/strata/program
STATE_ROOT=/var/lib/strata
SERVICE_HOME=/var/lib/strata/home
CONFIG_DIR=/etc/strata
CONFIG_PATH=/etc/strata/strata.conf
UNIT_PATH=/etc/systemd/system/strata.service
SERVICE_NAME=strata.service
SERVICE_USER=strata
SERVICE_GROUP=strata
BACKUP_DIR=/var/backups/strata
REDIS_CONFIG=/etc/redis/redis.conf
REDIS_ACL_FILE=/etc/redis/strata-users.acl

DRY_RUN=0
RELEASE_INPUT=''
TRANSACTION=0
COMMITTED=0
CHANGE_LOG=()

EXISTING_CONFIG=0
EXISTING_PROGRAM=0
EXISTING_SERVICE=0
EXISTING_ADMIN_HASH=''
declare -A EXISTING=()
declare -A NEWCFG=()
declare -A MANAGED_KEYS=()

CONFIG_KEYS=(
  db_host db_port db_user db_password db_sslmode
  db_name dbfilter list_db
  redis_url redis_user redis_password redis_ca_file
  http_interface http_port https
  certificate certificate_key
  acme_directory acme_names acme_email acme_agree_terms
  data_dir files_dir secrets_dir addons_path client_dir
  limit_time_real limit_memory_mb max_cron_threads
  sentry_dsn monitor_url monitor_key monitor_name
)
for _key in "${CONFIG_KEYS[@]}"; do MANAGED_KEYS[$_key]=1; done
unset _key

# Clear every inherited PG*, STRATA_*, AWS_* and Redis CLI credential variable from this process and its children.
for _name in $(compgen -e); do
  case $_name in
    PG*|STRATA_*|AWS_*|REDISCLI_AUTH) unset "$_name" ;;
  esac
done
unset _name

DO_POSTGRES=0
PG_INSTALL=0
DB_HOST=''
DB_PORT=''
DB_USER=''
DB_PASSWORD=''
DB_SSLMODE=''
DB_NAME=''
DB_FILTER=''
LIST_DB=0
DB_ANSWERED=0
PG_ADMIN_USER=''
PG_ADMIN_PASSWORD=''
PG_INSTALLER_SOURCE=''
APT_UPDATED=0
PSQL_BIN=''
PSQL_OUT=''
PSQL_ERR=''
PSQL_ERR_FILE=''

DO_REDIS=0
REDIS_INSTALL=0
REDIS_URL=''
REDIS_USER=''
REDIS_PASSWORD=''
REDIS_CA_FILE=''

DO_STRATA=0
RELEASE_ROOT=''
RELEASE_EXE=''
RELEASE_CLIENT_REL=''
RELEASE_FILES=()
declare -A RELEASE_HASHES=()
STAGED_PROGRAM=''

DO_CONFIG=0
CONFIG_DIRTY=0
CFG_BUILT=0
CHANGE_ADMIN=0
NEW_ADMIN_PASSWORD=''

DO_SERVICE=0
HAS_SERVICE_ACCOUNT=0
SERVICE_TOUCHED=0
SERVICE_REGISTERED_THIS_RUN=0
SERVICE_WAS_RUNNING=0
SERVICE_ACCOUNT_CREATED=0
SERVICE_GROUP_CREATED=0
UNIT_APPLIED=0
HAD_OLD_UNIT=0
OLD_UNIT_TEXT=''
MIGRATION_MAY_HAVE_RUN=0
BACKUP_FILES=()
UNIT_TEMP=''
REDIS_ACL_TEMP=''
BACKUP_TEMP=''

TEMP_CONFIG=''
PREVIOUS_CONFIG_TEMP=''
PROGRAM_SWITCH=0
PROGRAM_ROLLBACK=''
PROGRAM_HAD_OLD=0
CONFIG_APPLIED=0
HAD_OLD_CONFIG=0
OLD_CONFIG_TEXT=''
UPGRADE_APPS=''

usage() {
  cat <<'EOF'
Usage: sudo bash installer/install.sh [--dry-run] [--release-dir DIR]

Installs or updates Strata on Debian or Ubuntu using apt and systemd.
Each step asks first and can be skipped. Secrets are read without echo.

  --dry-run             print the planned steps and change nothing
  --release-dir DIR     built release containing strata, apps/ and client/
  -h, --help            show this help
EOF
}

add_change() {
  CHANGE_LOG+=("$1")
}

warn() {
  printf 'Warning: %s\n' "$*" >&2
}

# Refuses to continue unless python3's PBKDF2-HMAC-SHA-256 agrees with the RFC 7677 example vector.
assert_scram_self_check() {
  local result expected='SCRAM-SHA-256$4096:W22ZaJ0SNY7soEsUEjb6gQ==$WG5d8oPm3OtcPnkdi4Uo7BkeZkBFzpcXkuLmtbsT4qY=:wfPLwcE6nTWhTAmQ7tl2KeoiWGPlZqQxSrmfPwDl2dU='
  if ! command -v python3 >/dev/null 2>&1; then
    die 'python3 is needed to check and make PostgreSQL SCRAM-SHA-256 verifiers.'
  fi
  if ! result=$(python3 -c 'import base64,hashlib,hmac
salt=base64.b64decode("W22ZaJ0SNY7soEsUEjb6gQ==")
salted=hashlib.pbkdf2_hmac("sha256",b"pencil",salt,4096)
client=hmac.new(salted,b"Client Key",hashlib.sha256).digest()
stored=hashlib.sha256(client).digest()
server=hmac.new(salted,b"Server Key",hashlib.sha256).digest()
print("SCRAM-SHA-256$4096:%s$%s:%s" % (base64.b64encode(salt).decode(),base64.b64encode(stored).decode(),base64.b64encode(server).decode()))' 2>/dev/null); then
    die 'The PostgreSQL SCRAM-SHA-256 verifier self-check could not run with python3.'
  fi
  if [[ $result != "$expected" ]]; then
    die 'The PostgreSQL SCRAM-SHA-256 verifier self-check did not match RFC 7677; refusing to continue.'
  fi
}

# Makes a SCRAM-SHA-256 password verifier with python3's hashlib and hmac; the password arrives on stdin.
make_scram_verifier() {
  local password=$1 verifier
  if [[ ! $password =~ ^[!-~]+$ ]]; then
    die 'Database passwords must use only printable ASCII characters without spaces (0x21 to 0x7E): PostgreSQL normalizes other characters before hashing, so the SCRAM-SHA-256 verifier would not match.'
  fi
  if ! verifier=$(printf '%s' "$password" | python3 -c 'import sys,os,base64,hashlib,hmac
password=sys.stdin.buffer.read()
salt=os.urandom(16)
salted=hashlib.pbkdf2_hmac("sha256",password,salt,4096)
client=hmac.new(salted,b"Client Key",hashlib.sha256).digest()
stored=hashlib.sha256(client).digest()
server=hmac.new(salted,b"Server Key",hashlib.sha256).digest()
print("SCRAM-SHA-256$4096:%s$%s:%s" % (base64.b64encode(salt).decode(),base64.b64encode(stored).decode(),base64.b64encode(server).decode()))' 2>/dev/null); then
    die 'Could not compute a PostgreSQL SCRAM-SHA-256 verifier with python3.'
  fi
  if [[ ! $verifier =~ ^SCRAM-SHA-256\$4096:[A-Za-z0-9+/]+=*\$[A-Za-z0-9+/]+=*:[A-Za-z0-9+/]+=*$ ]]; then
    die 'The PostgreSQL SCRAM-SHA-256 verifier had an unexpected shape.'
  fi
  REPLY_VALUE=$verifier
}

# Makes a random password from URL-safe printable characters.
make_random_password() {
  local password
  if ! password=$(python3 -c 'import secrets; print(secrets.token_urlsafe(32))' 2>/dev/null); then
    die 'Could not generate a random password with python3.'
  fi
  if [[ ! $password =~ ^[A-Za-z0-9_-]{40,}$ ]]; then
    die 'The generated password had an unexpected shape.'
  fi
  REPLY_VALUE=$password
}

print_changes() {
  local item
  printf '\nChanges made by this run:\n'
  if ((${#CHANGE_LOG[@]} == 0)); then
    printf '  (none)\n'
  else
    for item in "${CHANGE_LOG[@]}"; do
      printf '  - %s\n' "$item"
    done
  fi
}

trim() {
  local text=$1
  text=${text#"${text%%[![:space:]]*}"}
  text=${text%"${text##*[![:space:]]}"}
  printf '%s' "$text"
}

cleanup_scratch() {
  if [[ -n ${PSQL_ERR_FILE:-} && -f $PSQL_ERR_FILE ]]; then
    rm -f -- "$PSQL_ERR_FILE" 2>/dev/null || true
  fi
  PSQL_ERR_FILE=''
  if [[ -n ${UNIT_TEMP:-} && -f $UNIT_TEMP ]]; then
    rm -f -- "$UNIT_TEMP" 2>/dev/null || true
  fi
  UNIT_TEMP=''
  if [[ -n ${REDIS_ACL_TEMP:-} && -f $REDIS_ACL_TEMP ]]; then
    rm -f -- "$REDIS_ACL_TEMP" 2>/dev/null || true
  fi
  REDIS_ACL_TEMP=''
  if [[ -n ${BACKUP_TEMP:-} && -f $BACKUP_TEMP ]]; then
    rm -f -- "$BACKUP_TEMP" 2>/dev/null || true
  fi
  BACKUP_TEMP=''
  if [[ -n ${PREVIOUS_CONFIG_TEMP:-} && -f $PREVIOUS_CONFIG_TEMP ]]; then
    rm -f -- "$PREVIOUS_CONFIG_TEMP" 2>/dev/null || true
  fi
  PREVIOUS_CONFIG_TEMP=''
}

runtime_changes_pending() {
  (( ! COMMITTED )) && { (( TRANSACTION )) || [[ -n $TEMP_CONFIG || -n $STAGED_PROGRAM || $PROGRAM_SWITCH -eq 1 || $CONFIG_APPLIED -eq 1 || $UNIT_APPLIED -eq 1 ]]; }
}

restore_old_unit() {
  local temp restore_ok=0
  if (( HAD_OLD_UNIT )); then
    temp="$UNIT_PATH.restore.$$.$RANDOM"
    if (umask 077; printf '%s' "$OLD_UNIT_TEXT" > "$temp") &&
       chown -h root:root -- "$temp" && chmod 0644 -- "$temp" &&
       mv -f -- "$temp" "$UNIT_PATH" &&
       systemctl daemon-reload >/dev/null 2>&1; then
      printf 'Restored the previous systemd unit.\n' >&2
      restore_ok=1
    else
      rm -f -- "$temp" 2>/dev/null || true
      warn "Could not restore the previous systemd unit $UNIT_PATH."
    fi
  else
    if rm -f -- "$UNIT_PATH" && systemctl daemon-reload >/dev/null 2>&1; then
      printf 'Removed the refreshed systemd unit.\n' >&2
      restore_ok=1
    else
      warn "Could not remove the systemd unit $UNIT_PATH."
    fi
  fi
  UNIT_APPLIED=0
  return $((1 - restore_ok))
}

rollback_runtime() {
  set +e
  local failed=0 restore failed_program program_move_failed=0
  if (( SERVICE_TOUCHED )); then
    if ! systemctl stop "$SERVICE_NAME" >/dev/null 2>&1; then
      warn 'Could not confirm that the new service stopped during rollback.'
      failed=1
    fi
  fi
  if (( CONFIG_APPLIED )); then
    if (( HAD_OLD_CONFIG )); then
      restore="$CONFIG_DIR/strata.conf.restore.$$.$RANDOM"
      if (umask 077; printf '%s' "$OLD_CONFIG_TEXT" > "$restore") &&
         protect_config_file "$restore" &&
         mv -f -- "$restore" "$CONFIG_PATH" &&
         protect_config_file "$CONFIG_PATH"; then
        printf 'Rolled back the configuration file.\n' >&2
      else
        warn 'Could not roll back the configuration file.'
        failed=1
      fi
    else
      if rm -f -- "$CONFIG_PATH"; then
        printf 'Removed the new configuration file.\n' >&2
      else
        warn 'Could not remove the new configuration file.'
        failed=1
      fi
    fi
    CONFIG_APPLIED=0
  fi
  if [[ -n $TEMP_CONFIG && -f $TEMP_CONFIG ]]; then
    if ! rm -f -- "$TEMP_CONFIG"; then
      warn "Could not remove temporary configuration $TEMP_CONFIG."
      failed=1
    fi
    TEMP_CONFIG=''
  fi
  if (( PROGRAM_SWITCH )); then
    if [[ -d $PROGRAM_DIR ]] && [[ ! -L $PROGRAM_DIR ]]; then
      failed_program="${PROGRAM_DIR}.failed"
      if [[ -e $failed_program || -L $failed_program ]] && ! remove_program_copy "$failed_program"; then
        warn "Could not remove the previous failed program copy $failed_program."
        failed=1
        program_move_failed=1
      elif mv -- "$PROGRAM_DIR" "$failed_program"; then
        printf 'Kept the failed new program at %s\n' "$failed_program" >&2
      else
        warn 'Could not move the failed new program aside.'
        failed=1
        program_move_failed=1
      fi
    fi
    if (( PROGRAM_HAD_OLD )); then
      if (( ! program_move_failed )) && [[ -n $PROGRAM_ROLLBACK && -d $PROGRAM_ROLLBACK ]] &&
         mv -- "$PROGRAM_ROLLBACK" "$PROGRAM_DIR"; then
        printf 'Restored the previous Strata program.\n' >&2
      else
        warn 'Could not restore the previous Strata program; manual recovery is needed.'
        failed=1
      fi
    fi
    PROGRAM_SWITCH=0
    PROGRAM_ROLLBACK=''
  fi
  if (( UNIT_APPLIED )); then
    if ! restore_old_unit; then failed=1; fi
  fi
  if (( SERVICE_REGISTERED_THIS_RUN )) && (( ! EXISTING_SERVICE )); then
    systemctl disable --now "$SERVICE_NAME" >/dev/null 2>&1 || true
    if rm -f -- "$UNIT_PATH" && systemctl daemon-reload >/dev/null 2>&1; then
      printf 'Removed the newly installed systemd unit after the failed first start.\n' >&2
    else
      warn "Could not remove the new systemd unit $UNIT_PATH."
      failed=1
    fi
    SERVICE_REGISTERED_THIS_RUN=0
  elif (( TRANSACTION && EXISTING_SERVICE && SERVICE_TOUCHED )); then
    if (( failed )); then
      warn 'Not restarting the previous service because rollback was incomplete.'
    elif (( MIGRATION_MAY_HAVE_RUN )); then
      warn 'The new version may already have migrated the database, so the old Strata version was NOT started. Restore the database from the backup before starting the old version.'
    elif (( SERVICE_WAS_RUNNING )); then
      if systemctl start "$SERVICE_NAME" >/dev/null 2>&1; then
        printf 'Restarted the previous Strata service.\n' >&2
      else
        warn 'Could not restart the previous Strata service; inspect it manually.'
      fi
    else
      printf 'Left the previous Strata service stopped, as it was before this run.\n' >&2
    fi
  fi
  if (( MIGRATION_MAY_HAVE_RUN )); then
    if (( ${#BACKUP_FILES[@]} > 0 )); then
      warn "A database migration may have run. Backups are at: ${BACKUP_FILES[*]}"
    else
      warn 'A database migration may have run. No database backup was taken.'
    fi
  fi
  if (( SERVICE_ACCOUNT_CREATED )); then
    if userdel "$SERVICE_USER" >/dev/null 2>&1; then
      printf 'Removed newly created system user %s after the failed first install.\n' "$SERVICE_USER" >&2
      SERVICE_ACCOUNT_CREATED=0
    else
      warn "Could not remove the newly created system user $SERVICE_USER."
      failed=1
    fi
  fi
  if (( SERVICE_GROUP_CREATED )); then
    if groupdel "$SERVICE_GROUP" >/dev/null 2>&1; then
      printf 'Removed newly created system group %s after the failed first install.\n' "$SERVICE_GROUP" >&2
      SERVICE_GROUP_CREATED=0
    else
      warn "Could not remove the newly created system group $SERVICE_GROUP."
      failed=1
    fi
  fi
  if [[ -n $STAGED_PROGRAM && -d $STAGED_PROGRAM ]]; then
    if ! rm -rf -- "$STAGED_PROGRAM"; then
      warn "Could not remove staged program $STAGED_PROGRAM."
      failed=1
    fi
    STAGED_PROGRAM=''
  fi
  if (( failed )); then
    printf 'ROLLBACK INCOMPLETE: repair the paths above manually before starting Strata.\n' >&2
  fi
  set -e
}

finish_failure() {
  local status=$1 message=$2
  trap - ERR INT TERM HUP
  set +e
  if runtime_changes_pending; then
    rollback_runtime
  fi
  cleanup_scratch
  set -e
  printf '\nInstaller stopped: %s\n' "$message" >&2
  print_changes >&2
  exit "$status"
}

die() {
  finish_failure 1 "$*"
}

on_error() {
  local status=$?
  finish_failure "$status" "a command failed (exit $status)."
}

ask_text() {
  # prompt default allow-empty clearable absolute-path
  local prompt=$1 default=${2-} allow_empty=${3:-0} clearable=${4:-0} absolute=${5:-0}
  local answer
  while :; do
    if [[ -n $default ]]; then
      IFS= read -r -p "$prompt [$default]: " answer || die 'Input ended.'
    else
      IFS= read -r -p "$prompt: " answer || die 'Input ended.'
    fi
    if [[ -z $answer ]]; then
      answer=$default
    else
      answer=$(trim "$answer")
    fi
    if (( clearable )) && [[ $answer == '-' ]]; then
      REPLY_VALUE=''
      return 0
    fi
    if (( ! allow_empty )) && [[ -z $answer ]]; then
      warn 'A value is needed.'
      continue
    fi
    if [[ $answer == *$'\n'* || $answer == *$'\r'* ]]; then
      warn 'Use one line.'
      continue
    fi
    if (( absolute )) && [[ -n $answer && $answer != /* ]]; then
      warn 'Give a full path.'
      continue
    fi
    REPLY_VALUE=$answer
    return 0
  done
}

ask_yes_no() {
  local prompt=$1 default=${2:-0} hint='[y/N]' answer
  if (( default )); then hint='[Y/n]'; fi
  while :; do
    IFS= read -r -p "$prompt $hint: " answer || die 'Input ended.'
    if [[ -z $answer ]]; then
      ANSWER=$default
    else
      case "${answer,,}" in
        y|yes) ANSWER=1 ;;
        n|no) ANSWER=0 ;;
        *) warn 'Answer yes or no.'; continue ;;
      esac
    fi
    return 0
  done
}

ask_choice() {
  local prompt=$1 choices_text=$2 default=$3 answer choice
  local -a choices
  read -r -a choices <<< "$choices_text"
  while :; do
    IFS= read -r -p "$prompt ($choices_text) [$default]: " answer || die 'Input ended.'
    if [[ -z $answer ]]; then answer=$default; fi
    answer=${answer,,}
    for choice in "${choices[@]}"; do
      if [[ $answer == "$choice" ]]; then
        REPLY_VALUE=$choice
        return 0
      fi
    done
    warn "Choose one of: $choices_text."
  done
}

ask_whole_number() {
  local prompt=$1 default=$2 least=$3 most=$4 value
  while :; do
    ask_text "$prompt" "$default" 0 0 0
    value=$REPLY_VALUE
    if [[ $value =~ ^[0-9]+$ ]] && (( 10#$value >= least && 10#$value <= most )); then
      REPLY_VALUE=$((10#$value))
      return 0
    fi
    warn "Give a whole number from $least to $most."
  done
}

ask_hidden_once() {
  local prompt=$1 answer
  IFS= read -r -s -p "$prompt: " answer || die 'Input ended.'
  printf '\n' >&2
  REPLY_VALUE=$answer
}

# Asks for the same new secret again and keeps it only when both entries match.
confirm_new_secret() {
  local first=$1 second
  ask_hidden_once 'the same again'
  second=$REPLY_VALUE
  if [[ $first != "$second" ]]; then warn 'The two values were not the same.'; return 1; fi
  REPLY_VALUE=$first
  return 0
}

ask_new_secret() {
  local prompt=$1 minimum=${2:-1} printable_only=${3:-0}
  local first
  while :; do
    ask_hidden_once "$prompt"
    first=$REPLY_VALUE
    if [[ -z $first ]]; then warn 'A value is needed.'; continue; fi
    if (( ${#first} < minimum )); then warn "Use at least $minimum characters."; continue; fi
    if [[ $first == *[[:cntrl:]]* ]]; then warn 'Use one line without control characters.'; continue; fi
    if [[ $first != "$(trim "$first")" ]]; then warn 'Do not start or end the value with spaces.'; continue; fi
    if (( printable_only )) && [[ ! $first =~ ^[!-~]+$ ]]; then
      warn 'Use printable ASCII characters without spaces (0x21 to 0x7E).'
      continue
    fi
    if confirm_new_secret "$first"; then return 0; fi
  done
}

ask_secret_value() {
  # prompt current minimum allow-clear printable-only
  local prompt=$1 current=${2-} minimum=${3:-0} allow_clear=${4:-0} printable_only=${5:-0} first hint
  if (( printable_only )) && [[ -n $current && ! $current =~ ^[!-~]+$ ]]; then
    warn 'The current value cannot be kept: use only printable ASCII characters without spaces (0x21 to 0x7E).'
    current=''
  fi
  while :; do
    if [[ -n $current ]]; then
      hint="$prompt [Enter keeps the current value"
      if (( allow_clear )); then hint="$hint; type - to clear"; fi
      hint="$hint]"
      ask_hidden_once "$hint"
      first=$REPLY_VALUE
      if [[ -z $first ]]; then REPLY_VALUE=$current; return 0; fi
      if [[ $first == '-' ]] && (( allow_clear )); then REPLY_VALUE=''; return 0; fi
    else
      hint="$prompt"
      if (( allow_clear )); then hint="$hint [blank leaves it empty]"; fi
      ask_hidden_once "$hint"
      first=$REPLY_VALUE
      if [[ -z $first ]] && (( allow_clear )); then REPLY_VALUE=''; return 0; fi
    fi
    if [[ -z $first ]]; then warn 'A value is needed.'; continue; fi
    if (( ${#first} < minimum )); then warn "Use at least $minimum characters."; continue; fi
    if [[ $first == *[[:cntrl:]]* ]] || [[ $first != "$(trim "$first")" ]]; then
      warn 'Use one line without control characters or surrounding spaces.'
      continue
    fi
    if (( printable_only )) && [[ ! $first =~ ^[!-~]+$ ]]; then
      warn 'Use printable ASCII characters without spaces (0x21 to 0x7E).'
      continue
    fi
    if confirm_new_secret "$first"; then return 0; fi
  done
}

existing_value() {
  local key=$1 fallback=${2-}
  if [[ -n ${EXISTING[$key]+set} ]]; then
    printf '%s' "${EXISTING[$key]}"
  else
    printf '%s' "$fallback"
  fi
}

existing_bool() {
  local key=$1 fallback=$2 value
  value=$(existing_value "$key" '')
  if [[ -z $value ]]; then ANSWER=$fallback; return 0; fi
  case "${value,,}" in
    false|no|off|0) ANSWER=0 ;;
    *) ANSWER=1 ;;
  esac
}

is_loopback_address() {
  case "$1" in
    127.0.0.1|localhost|::1) return 0 ;;
    *) return 1 ;;
  esac
}

validate_database_name() {
  local name=$1 what=$2
  if [[ ! $name =~ ^[a-z_][a-z0-9_]{0,62}$ ]]; then
    die "$what has to be a lower-case PostgreSQL name: letters, digits and underscores, at most 63 characters."
  fi
  if [[ $name == pg_* ]]; then
    die "$what cannot start with pg_: PostgreSQL reserves that prefix."
  fi
}

quote_identifier() {
  local name=$1
  REPLY_VALUE="\"${name//\"/\"\"}\""
}

quote_sql_literal() {
  local value=$1
  REPLY_VALUE="'${value//\'/\'\'}'"
}

default_sslmode_for_host() {
  local host=$1 current=${2-} previous=${3-}
  case "$current" in
    disable|allow|prefer|require|verify-ca|verify-full)
      if [[ -z $previous || ${previous,,} == "${host,,}" ]]; then printf '%s' "$current"; return 0; fi
      ;;
  esac
  if is_loopback_address "$host"; then
    printf 'prefer'
  else
    printf 'verify-full'
  fi
}

validate_redis_url() {
  local url=$1 scheme authority path host port_text database label rest inner
  if [[ -z $url ]]; then die 'A Redis address is needed when the servers share a Redis.'; fi
  if [[ $url =~ ^rediss?://[^/?#]*@ ]]; then
    die 'Redis address must not contain a user name or password; use redis_user and redis_password instead.'
  fi
  if [[ ! $url =~ ^(redis|rediss)://([^/?#]+)(/[^/?#]*)?$ ]]; then
    die 'Redis address must look like redis://host[:port][/database] or rediss://host[:port][/database], with no user name or password in it.'
  fi
  scheme=${BASH_REMATCH[1]}
  authority=${BASH_REMATCH[2]}
  path=${BASH_REMATCH[3]-}
  host=''
  port_text=''
  if [[ $authority == \[* ]]; then
    if [[ ! $authority =~ ^\[([0-9A-Fa-f:.]+)\](:([0-9]+))?$ ]]; then
      die 'Redis address brackets must hold an IPv6 address, with an optional port after the closing bracket.'
    fi
    inner=${BASH_REMATCH[1]}
    port_text=${BASH_REMATCH[3]-}
    if [[ $inner != *:* ]]; then die 'Redis address brackets must hold an IPv6 address.'; fi
    host="[$inner]"
  else
    if [[ $authority == *:* ]]; then
      if [[ ! $authority =~ ^([^:]+):([0-9]+)$ ]]; then
        die 'Redis address host and port must look like host:port.'
      fi
      authority=${BASH_REMATCH[1]}
      port_text=${BASH_REMATCH[2]}
    fi
    rest=$authority
    while :; do
      label=${rest%%.*}
      if [[ ! $label =~ ^[A-Za-z0-9]([A-Za-z0-9-]*[A-Za-z0-9])?$ ]]; then
        die 'Redis address host must be a host name, an IPv4 address or a bracketed IPv6 address.'
      fi
      if [[ $rest == *.* ]]; then rest=${rest#*.}; else break; fi
    done
    host=$authority
  fi
  if [[ -n $port_text ]]; then
    if [[ ${#port_text} -gt 5 || ! $port_text =~ ^[0-9]+$ ]] || (( 10#$port_text < 1 || 10#$port_text > 65535 )); then
      die 'Redis address port must be a whole number from 1 to 65535.'
    fi
  fi
  if [[ -n $path ]]; then
    database=${path#/}
    if [[ ! $database =~ ^(0|[1-9][0-9]?)$ ]] || (( 10#$database > 15 )); then
      die 'Redis address database must be a whole number from 0 to 15.'
    fi
  fi
  if [[ $scheme == redis ]]; then
    case "${host,,}" in
      localhost|127.0.0.1|'[::1]') ;;
      *) die "redis:// is only allowed for this computer (localhost, 127.0.0.1 or [::1]); use rediss:// for another computer such as $host." ;;
    esac
  fi
}

find_existing_installation() {
  if [[ -L $STATE_ROOT ]]; then die "Refusing a symbolic-link state folder: $STATE_ROOT"; fi
  if [[ -e $STATE_ROOT && ! -d $STATE_ROOT ]]; then die "The state folder is not a directory: $STATE_ROOT"; fi
  if (( DRY_RUN == 0 )) && [[ -d $STATE_ROOT ]]; then
    local owner group mode
    read -r owner group mode < <(stat -c '%u %g %a' -- "$STATE_ROOT")
    if [[ $owner != 0 ]] || (( (8#$mode & 0022) != 0 )); then
      die "The state folder $STATE_ROOT must be owned by root and not writable by group or other before it is read."
    fi
  fi
  if [[ -L $CONFIG_PATH ]]; then die "Refusing a symbolic-link configuration: $CONFIG_PATH"; fi
  if [[ -L $PROGRAM_DIR ]]; then die "Refusing a symbolic-link program folder: $PROGRAM_DIR"; fi
  if [[ -L $UNIT_PATH ]]; then die "Refusing a symbolic-link systemd unit: $UNIT_PATH"; fi
  if [[ -f $CONFIG_PATH ]]; then EXISTING_CONFIG=1; fi
  if [[ -d $PROGRAM_DIR ]]; then EXISTING_PROGRAM=1; fi
  if [[ -f $UNIT_PATH ]]; then EXISTING_SERVICE=1; fi
  if (( EXISTING_SERVICE )) && command -v systemctl >/dev/null 2>&1 && systemctl is-active --quiet "$SERVICE_NAME" 2>/dev/null; then
    SERVICE_WAS_RUNNING=1
  fi
  if (( EXISTING_CONFIG && DRY_RUN == 0 )); then
    read_existing_config
    EXISTING_ADMIN_HASH=$(existing_value admin_passwd '')
  fi
}

read_existing_config() {
  local line trimmed section='' key value
  EXISTING=()
  while IFS= read -r line || [[ -n $line ]]; do
    trimmed=$(trim "$line")
    if [[ $trimmed =~ ^\[(.+)\]$ ]]; then
      section=$(trim "${BASH_REMATCH[1]}")
      continue
    fi
    if [[ ${section,,} != options || -z $trimmed || $trimmed == \#* || $trimmed == \;* ]]; then
      continue
    fi
    if [[ $trimmed =~ ^([^=:]+)[[:space:]]*[=:][[:space:]]*(.*)$ ]]; then
      key=$(trim "${BASH_REMATCH[1]}")
      key=${key,,}
      value=$(trim "${BASH_REMATCH[2]}")
      EXISTING[$key]=$value
    fi
  done < "$CONFIG_PATH"
}

validate_root_only_ancestors() {
  local path=$1 what=$2 current='' part owner group mode links type
  local -a parts
  IFS=/ read -r -a parts <<< "${path#/}"
  for part in "${parts[@]}"; do
    current="$current/$part"
    if [[ -L $current ]]; then die "$what path cannot contain a symbolic link: $current"; fi
    if [[ ! -e $current ]]; then die "$what path does not exist: $current"; fi
    IFS='|' read -r type owner group mode links < <(stat -c '%F|%u|%g|%a|%h' -- "$current")
    if [[ $owner != 0 ]] || (( (8#$mode & 0022) != 0 )); then
      die "$what path component must be root-owned and not writable by group or other: $current"
    fi
  done
}

manifest_path_valid() {
  local rel=$1 segment
  case "$rel" in
    ''|/*|*\\*|*/|*//*|*[[:cntrl:]]*) return 1 ;;
  esac
  local -a parts
  IFS=/ read -r -a parts <<< "$rel"
  for segment in "${parts[@]}"; do
    case "$segment" in
      ''|.|..) return 1 ;;
    esac
  done
  return 0
}

get_release_layout() {
  local input=$1 full rel entry type owner group mode links hash listed line
  local -a all_rels=() copy_rels=()
  local -A copy_set=() declared=()
  if [[ -z $input ]]; then die 'Name the built release folder.'; fi
  if [[ -L $input ]]; then die "Release folder cannot be a symbolic link: $input"; fi
  if [[ ! -d $input ]]; then die "Release folder not found: $input"; fi
  full=$(cd "$input" && pwd -P) || die "Cannot resolve release folder: $input"
  if [[ -L $full ]]; then die "Release folder cannot be a symbolic link: $full"; fi
  if (( DRY_RUN == 0 )); then
    validate_root_only_ancestors "$full" 'Release folder'
    read -r owner group mode < <(stat -c '%u %g %a' -- "$full")
    if [[ $owner != 0 ]]; then die "Release folder must be owned by root: $full"; fi
    if (( (8#$mode & 0022) != 0 )); then die "Release folder must not be writable by group or other: $full"; fi
  fi
  while IFS= read -r -d '' entry; do
    rel=${entry#"$full"/}
    if ! manifest_path_valid "$rel"; then die "Release entry has an unsafe path: $rel"; fi
    if [[ -L $entry ]]; then die "Release cannot contain symbolic links: $entry"; fi
    IFS='|' read -r type owner group mode links < <(stat -c '%F|%u|%g|%a|%h' -- "$entry")
    case "$type" in
      'regular file') ;;
      directory) ;;
      *) die "Release contains a non-regular entry: $entry" ;;
    esac
    if (( DRY_RUN == 0 )); then
      if [[ $owner != 0 ]]; then die "Release entries must be owned by root: $entry"; fi
      if (( (8#$mode & 0022) != 0 )); then die "Release entry must not be writable by group or other: $entry"; fi
    fi
    if [[ $type == 'regular file' && $links != 1 ]]; then
      die "Release cannot contain a file with $links hard links: $entry"
    fi
    all_rels+=("$rel")
  done < <(find -P "$full" -mindepth 1 -print0)
  if [[ ! -d "$full/apps" || -L "$full/apps" ]]; then die "Release has no apps folder: $full"; fi
  if [[ ! -d "$full/client" || -L "$full/client" ]]; then die "Release has no client folder: $full"; fi
  if [[ ! -f "$full/strata" || -L "$full/strata" ]]; then die "Release has no strata executable: $full"; fi
  if [[ ! -f "$full/strata.sha256" || -L "$full/strata.sha256" ]]; then
    die "Release has no strata.sha256 list of SHA-256 hashes: $full"
  fi
  for rel in "${all_rels[@]}"; do
    if [[ $(stat -c '%F' -- "$full/$rel") == 'directory' ]]; then continue; fi
    if [[ $rel == strata || ( $rel != */* && ( $rel == *.so || $rel == *.so.* ) ) || $rel == apps/* || $rel == client/* ]]; then
      if [[ $rel == strata.sha256 ]]; then continue; fi
      copy_rels+=("$rel")
      copy_set[$rel]=1
    fi
  done
  if [[ -z ${copy_set[strata]+x} ]]; then die "Release has no strata executable: $full"; fi
  if [[ -n ${copy_set[client/dist/index.html]+x} ]]; then
    RELEASE_CLIENT_REL='client/dist'
  elif [[ -n ${copy_set[client/index.html]+x} ]]; then
    RELEASE_CLIENT_REL='client'
  else
    die "Release client folder has neither client/dist/index.html nor client/index.html: $full"
  fi
  while IFS= read -r line || [[ -n $line ]]; do
    line=${line%$'\r'}
    if [[ $line =~ ^[[:space:]]*$ ]]; then continue; fi
    if [[ ! $line =~ ^([0-9a-fA-F]{64})\ [\ *](.+)$ ]]; then
      die "Each line of $full/strata.sha256 must be '<64 hexadecimal digits>  <relative path>'."
    fi
    hash=${BASH_REMATCH[1],,}
    listed=${BASH_REMATCH[2]}
    while [[ $listed == ./* ]]; do listed=${listed#./}; done
    if ! manifest_path_valid "$listed"; then die "Release hash list has an invalid relative path: $listed"; fi
    if [[ -n ${declared[$listed]+x} ]]; then die "Release hash list names $listed twice."; fi
    if [[ $listed == strata.sha256 ]]; then die 'The release hash list must not list itself.'; fi
    declared[$listed]=$hash
  done < "$full/strata.sha256"
  for rel in "${copy_rels[@]}"; do
    if [[ -z ${declared[$rel]+x} ]]; then die "Release hash list $full/strata.sha256 does not list $rel."; fi
  done
  for rel in "${!declared[@]}"; do
    if [[ -z ${copy_set[$rel]+x} ]]; then die "Release hash list $full/strata.sha256 lists $rel, which is not copied from the release."; fi
  done
  if ! command -v sha256sum >/dev/null 2>&1; then die 'sha256sum is needed to check the release hashes.'; fi
  for rel in "${copy_rels[@]}"; do
    hash=$(sha256sum -- "$full/$rel" | awk '{print $1}') || die "Could not hash release file $rel."
    if [[ ${hash,,} != "${declared[$rel]}" ]]; then
      die "Release file $rel does not match its SHA-256 in $full/strata.sha256."
    fi
  done
  RELEASE_ROOT=$full
  RELEASE_EXE="$full/strata"
  RELEASE_FILES=("${copy_rels[@]}")
  RELEASE_HASHES=()
  for rel in "${copy_rels[@]}"; do RELEASE_HASHES[$rel]=${declared[$rel]}; done
}

show_dry_run() {
  local old_os
  old_os=$(uname -s 2>/dev/null || printf unknown)
  printf 'Strata installer for Linux - DRY RUN (no changes will be made)\n'
  if [[ $old_os != Linux ]]; then
    printf 'Note: this host is %s; the real installer supports Debian/Ubuntu Linux only.\n' "$old_os"
  fi
  find_existing_installation
  if (( EXISTING_CONFIG || EXISTING_PROGRAM || EXISTING_SERVICE )); then
    printf 'Existing installation: found; this run would offer update answers.\n'
  else
    printf 'Existing installation: not found; this run would ask first-install questions.\n'
  fi
  printf '\n1. PostgreSQL (optional):\n'
  printf '   Would ask whether to install distribution packages or use an existing server.\n'
  printf '   Debian/Ubuntu apt would install postgresql and postgresql-client only after yes.\n'
  printf '   Requires python3 for a local RFC 7677-checked SCRAM-SHA-256 verifier and self-check.\n'
  printf '   Would use the chosen db_sslmode for administrator and application connections;\n'
  printf '   a remote host defaults to verify-full. psql passwords would be exported only\n'
  printf '   inside a subshell that execs psql; stderr stays apart from the answer.\n'
  printf '   Would create role strata with LOGIN, CREATEDB only when dbfilter or list_db\n'
  printf '   needs it, never a superuser, and for one database a database owned by that\n'
  printf '   role with PUBLIC CONNECT and public-schema CREATE revoked.\n'
  printf '\n2. Redis (optional):\n'
  printf '   Would ask whether to set up or change shared Redis settings, then whether\n'
  printf '   the servers share a Redis. If yes, would ask for redis_url, redis_user,\n'
  printf '   redis_password (hidden) and redis_ca_file, checking that redis:// is only\n'
  printf '   used for this computer and that the database is 0 to 15. It would also ask\n'
  printf '   whether to install redis-server through apt. If installed here, Redis 6+ is\n'
  printf '   required and it is configured with an ACL user strata, a generated password,\n'
  printf '   the default user disabled, all channels allowed and publish checked, and the\n'
  printf '   address redis://127.0.0.1:6379/0.\n'
  printf '   The four settings would be written only when Redis is shared; otherwise\n'
  printf '   they would be left out or removed.\n'
  printf '\n3. Strata program:\n'
  if [[ -n $RELEASE_INPUT ]]; then
    get_release_layout "$RELEASE_INPUT"
    printf '   Release checked: %s (layout valid)\n' "$(basename "$RELEASE_ROOT")"
    printf '   Would require a root-owned release with no symlinks or hard links and pinned\n'
    printf '   SHA-256 hashes in strata.sha256, then copy its listed strata, runtime shared\n'
    printf '   libraries, apps/ and client/ to %s\n' "$PROGRAM_DIR"
    printf '   Client folder in configuration would be %s/%s\n' "$PROGRAM_DIR" "$RELEASE_CLIENT_REL"
  else
    printf '   Would ask for a built release folder and copy it to %s\n' "$PROGRAM_DIR"
  fi
  printf '   On update, the old copy would be kept beside it as %s.previous\n' "$PROGRAM_DIR"
  printf '   until the new service starts successfully.\n'
  printf '\n4. Configuration:\n'
  printf '   Would ask each value with a default and write %s\n' "$CONFIG_PATH"
  printf '   owned by root with group %s, mode 0640; only root and the service account may read it.\n' "$SERVICE_GROUP"
  printf '   addons_path and client_dir must be inside the root-owned program folder.\n'
  printf '   Secrets would be read hidden and never printed. The master password would\n'
  printf '   be sealed by: strata master-password -c <temporary configuration>\n'
  printf '   Database passwords must be printable ASCII without spaces (0x21 to 0x7E).\n'
  printf '   Settings written: db_host, db_port, db_user, db_password, db_sslmode,\n'
  printf '   db_name, dbfilter, list_db, http_interface, http_port, https, certificate,\n'
  printf '   certificate_key, acme_directory, acme_names, acme_email, acme_agree_terms,\n'
  printf '   data_dir, files_dir, secrets_dir, addons_path, client_dir, admin_passwd,\n'
  printf '   limit_time_real, limit_memory_mb, max_cron_threads, sentry_dsn, monitor_url,\n'
  printf '   monitor_key, monitor_name; redis_url, redis_user, redis_password and\n'
  printf '   redis_ca_file only when the servers share a Redis.\n'
  printf '\n5. Service:\n'
  printf '   Would require system user/group %s (no login shell, no other group members, no root) and %s\n' "$SERVICE_USER" "$UNIT_PATH"
  printf '   running at boot: %s/strata serve -c %s\n' "$PROGRAM_DIR" "$CONFIG_PATH"
  printf '   with HOME=%s, Restart=on-failure, NoNewPrivileges, ProtectSystem=strict,\n' "$SERVICE_HOME"
  printf '   ReadWritePaths=%s, ProtectHome, PrivateDevices, ProtectProc, RestrictNamespaces,\n' "$STATE_ROOT"
  printf '   RestrictAddressFamilies, SystemCallFilter=@system-service and CAP_NET_BIND_SERVICE\n'
  printf '   only for a low HTTP port or ACME; the unit is refreshed on update.\n'
  printf '\n6. Update:\n'
  printf '   On an existing installation, would offer changed answers, take a pg_dump -Fc\n'
  printf '   backup into the root-only %s folder and print its path, stop the unit if it\n' "$BACKUP_DIR"
  printf '   was running, replace the program and configuration, refresh the unit, optionally\n'
  printf '   run the upgrade as %s, then start the unit only if it was running before.\n' "$SERVICE_USER"
  printf '   If the new version fails after a migration may have run, the old version is not\n'
  printf '   started over the database; the administrator is told where the backup is.\n'
  printf '\nDry run finished. No files, users, units, packages or downloads were changed.\n'
}

read_database_selection() {
  local default_name=$1 default_many=$2 default_list=$3 default_filter=${4:-}
  if [[ -z $default_filter ]]; then default_filter='%d'; fi
  ask_yes_no 'Serve many databases with dbfilter instead of one db_name?' "$default_many"
  if (( ANSWER )); then
    ask_text 'dbfilter (%d is database name from host)' "$default_filter" 0 0 0
    DB_FILTER=$REPLY_VALUE
    if [[ -z $DB_FILTER || ${#DB_FILTER} -gt 256 ]]; then die 'dbfilter must be one nonempty line of at most 256 characters.'; fi
    DB_NAME=''
    ask_yes_no 'Keep the database manager (list_db)?' "$default_list"
    LIST_DB=$ANSWER
  else
    ask_text 'Database name (db_name)' "$default_name" 0 0 0
    DB_NAME=$REPLY_VALUE
    validate_database_name "$DB_NAME" 'db_name'
    DB_FILTER=''
    ask_yes_no 'Enable the database manager (list_db)?' "$default_list"
    LIST_DB=$ANSWER
  fi
}

read_database_answers() {
  # with-provisioning use-plan-connection
  local with_provisioning=${1:-0} use_plan_connection=${2:-0}
  local default_host default_port port_text parsed_port default_user default_ssl
  local default_filter default_many default_name default_list current_password minimum
  default_host=$(existing_value db_host localhost)
  default_port=5432
  port_text=$(existing_value db_port 5432)
  if [[ $port_text =~ ^[0-9]+$ ]] && (( 10#$port_text >= 1 && 10#$port_text <= 65535 )); then
    default_port=$((10#$port_text))
  fi
  default_user=$(existing_value db_user strata)
  default_filter=$(existing_value dbfilter '')
  default_many=0
  if [[ -n $default_filter ]]; then default_many=1; fi
  default_name=$(existing_value db_name strata)
  if [[ -z $default_name ]]; then default_name=strata; fi
  existing_bool list_db 1
  default_list=$ANSWER

  if (( use_plan_connection )); then
    DB_HOST=${DB_HOST:-localhost}
    DB_PORT=${DB_PORT:-5432}
  else
    ask_text 'PostgreSQL host' "$default_host" 0 0 0
    DB_HOST=$REPLY_VALUE
    ask_whole_number 'PostgreSQL port' "$default_port" 1 65535
    DB_PORT=$REPLY_VALUE
  fi
  ask_text 'PostgreSQL user for Strata' "$default_user" 0 0 0
  DB_USER=$REPLY_VALUE
  validate_database_name "$DB_USER" 'The Strata PostgreSQL user'
  default_ssl=$(default_sslmode_for_host "$DB_HOST" "$(existing_value db_sslmode '')" "$default_host")
  current_password=$(existing_value db_password '')
  minimum=1
  if (( with_provisioning )); then minimum=12; fi
  ask_secret_value 'PostgreSQL password for Strata' "$current_password" "$minimum" 0 1
  DB_PASSWORD=$REPLY_VALUE
  ask_choice 'PostgreSQL SSL mode' 'disable allow prefer require verify-ca verify-full' "$default_ssl"
  DB_SSLMODE=$REPLY_VALUE
  read_database_selection "$default_name" "$default_many" "$default_list" "$default_filter"
  DB_ANSWERED=1
}

read_postgres_step() {
  local default_name default_filter
  ask_yes_no 'Install a new local PostgreSQL server from Debian/Ubuntu packages?' 0
  PG_INSTALL=$ANSWER
  if (( PG_INSTALL )); then
    printf 'The distributed PostgreSQL package listens on localhost:5432 by default.\n'
    DB_HOST=localhost
    DB_PORT=5432
    PG_ADMIN_USER=postgres
    PG_ADMIN_PASSWORD=''
    DB_USER=$(existing_value db_user strata)
    ask_text 'PostgreSQL user for Strata' "$DB_USER" 0 0 0
    DB_USER=$REPLY_VALUE
    validate_database_name "$DB_USER" 'The Strata PostgreSQL user'
    ask_secret_value 'PostgreSQL password for Strata' "$(existing_value db_password '')" 12 0 1
    DB_PASSWORD=$REPLY_VALUE
    local default_ssl
    default_ssl=$(default_sslmode_for_host localhost "$(existing_value db_sslmode '')" "$(existing_value db_host 'localhost')")
    ask_choice 'PostgreSQL SSL mode' 'disable allow prefer require verify-ca verify-full' "$default_ssl"
    DB_SSLMODE=$REPLY_VALUE
    default_name=$(existing_value db_name strata)
    if [[ -z $default_name ]]; then default_name=strata; fi
    default_filter=$(existing_value dbfilter '')
    local default_many=0 default_list=1
    if [[ -n $default_filter ]]; then default_many=1; fi
    existing_bool list_db 1
    default_list=$ANSWER
    read_database_selection "$default_name" "$default_many" "$default_list" "$default_filter"
    DB_ANSWERED=1
    DO_POSTGRES=1
    return 0
  fi

  local default_host default_port_text default_port
  default_host=$(existing_value db_host localhost)
  default_port_text=$(existing_value db_port 5432)
  default_port=5432
  if [[ $default_port_text =~ ^[0-9]+$ ]] && (( 10#$default_port_text >= 1 && 10#$default_port_text <= 65535 )); then
    default_port=$((10#$default_port_text))
  fi
  ask_text 'Existing PostgreSQL host' "$default_host" 0 0 0
  DB_HOST=$REPLY_VALUE
  ask_whole_number 'Existing PostgreSQL port' "$default_port" 1 65535
  DB_PORT=$REPLY_VALUE
  ask_text 'PostgreSQL administrator user' 'postgres' 0 0 0
  PG_ADMIN_USER=$REPLY_VALUE
  ask_new_secret 'PostgreSQL administrator password (hidden)' 1 1
  PG_ADMIN_PASSWORD=$REPLY_VALUE
  read_database_answers 1 1
}

read_redis_step() {
  printf '\nRedis is optional. Several Strata servers of one installation can share one Redis for changes and shared counts.\n'
  local default_url current_user current_password current_ca default_share
  ask_yes_no 'Install redis-server from Debian/Ubuntu packages?' 0
  REDIS_INSTALL=$ANSWER
  default_share=0
  if [[ -n $(existing_value redis_url '') ]]; then default_share=1; fi
  if (( REDIS_INSTALL )); then default_share=1; fi
  ask_yes_no 'Do the servers share a Redis?' "$default_share"
  if (( ! ANSWER )); then
    if (( REDIS_INSTALL )); then
      warn 'A Redis installed here is configured for Strata with a generated ACL password; not installing it because sharing was answered No.'
      REDIS_INSTALL=0
    fi
    REDIS_URL=''
    REDIS_USER=''
    REDIS_PASSWORD=''
    REDIS_CA_FILE=''
    return 0
  fi
  if (( REDIS_INSTALL )); then
    redis_config_can_be_set || die 'The existing /etc/redis/redis.conf defines users or an aclfile; this installer will not overwrite them. Configure a password-protected Redis ACL user manually, or remove that configuration and rerun.'
    printf 'Redis installed here will listen on 127.0.0.1:6379 for Strata with the ACL user strata and a generated password.\n'
    REDIS_URL='redis://127.0.0.1:6379/0'
    REDIS_USER='strata'
    make_random_password
    REDIS_PASSWORD=$REPLY_VALUE
    REDIS_CA_FILE=''
    return 0
  fi
  default_url=$(existing_value redis_url '')
  current_user=$(existing_value redis_user '')
  current_password=$(existing_value redis_password '')
  current_ca=$(existing_value redis_ca_file '')
  ask_text 'Redis address (redis:// only to this computer; rediss:// to another; database 0 to 15)' "$default_url" 0 0 0
  REDIS_URL=$REPLY_VALUE
  validate_redis_url "$REDIS_URL"
  ask_text 'Redis ACL user name (may be blank)' "$current_user" 1 1 0
  REDIS_USER=$REPLY_VALUE
  ask_secret_value 'Redis password (hidden)' "$current_password" 1 1
  REDIS_PASSWORD=$REPLY_VALUE
  ask_text 'Redis CA certificate PEM file (full path; blank uses the system CAs)' "$current_ca" 1 1 1
  REDIS_CA_FILE=$REPLY_VALUE
  if [[ -n $REDIS_CA_FILE && ! -f $REDIS_CA_FILE ]]; then die "Redis CA file not found: $REDIS_CA_FILE"; fi
  return 0
}

state_path_nosymlink_normalized() {
  local path=$1 current='' part
  if [[ $path != /* ]]; then return 1; fi
  case "$path" in
    *//*|*/|*$'\n'*|*[[:cntrl:]]*) return 1 ;;
  esac
  local -a parts
  IFS=/ read -r -a parts <<< "${path#/}"
  for part in "${parts[@]}"; do
    if [[ -z $part || $part == . || $part == .. ]]; then return 1; fi
    current="$current/$part"
    if [[ -L $current ]]; then return 2; fi
  done
  return 0
}

validate_safe_state_folder() {
  # review: state folders must sit below the root-owned state root; every parent is root-owned and not writable by the service.
  local path=$1 what=$2 owner gid mode current service_uid service_gid last i
  local -a parts
  if [[ -z $path ]]; then return 0; fi
  local rc=0
  state_path_nosymlink_normalized "$path" || rc=$?
  if (( rc == 2 )); then die "$what cannot contain a symbolic link: $path"; fi
  if (( rc != 0 )); then die "$what must be a normalized full path without . or ..: $path"; fi
  if [[ $path != "$STATE_ROOT/"* ]]; then
    die "$what must be a dedicated folder inside $STATE_ROOT in this first version."
  fi
  if [[ -L $STATE_ROOT ]]; then die "The state folder cannot be a symbolic link: $STATE_ROOT"; fi
  if [[ -e $STATE_ROOT ]]; then
    if [[ ! -d $STATE_ROOT ]]; then die "The state folder is not a directory: $STATE_ROOT"; fi
    read -r owner gid mode < <(stat -c '%u %g %a' -- "$STATE_ROOT")
    if [[ $owner != 0 ]] || (( (8#$mode & 0022) != 0 )); then
      die "The state folder $STATE_ROOT must be owned by root and not writable by group or other."
    fi
  fi
  local rel=${path#"$STATE_ROOT"/}
  local -a parts
  IFS=/ read -r -a parts <<< "$rel"
  current=$STATE_ROOT
  last=$((${#parts[@]} - 1))
  for ((i = 0; i < last; i++)); do
    current="$current/${parts[i]}"
    if [[ -L $current ]]; then die "$what cannot contain a symbolic link: $current"; fi
    if [[ -e $current ]]; then
      if [[ ! -d $current ]]; then die "$what parent is not a folder: $current"; fi
      read -r owner gid mode < <(stat -c '%u %g %a' -- "$current")
      if [[ $owner != 0 ]] || (( (8#$mode & 0022) != 0 )); then
        die "$what parent folder must be owned by root and not writable by group or other: $current"
      fi
    fi
  done
  if [[ -L $path ]]; then die "$what cannot be a symbolic link: $path"; fi
  if [[ -e $path ]]; then
    if [[ ! -d $path ]]; then die "$what must be a folder: $path"; fi
    read -r owner gid mode < <(stat -c '%u %g %a' -- "$path")
    service_uid=$(getent passwd "$SERVICE_USER" 2>/dev/null | cut -d: -f3 || true)
    service_gid=$(getent group "$SERVICE_GROUP" 2>/dev/null | cut -d: -f3 || true)
    if [[ $owner != 0 && ( -z $service_uid || $owner != "$service_uid" ) ]]; then
      die "$what must be owned by root or $SERVICE_USER: $path"
    fi
    if [[ $gid != 0 && ( -z $service_gid || $gid != "$service_gid" ) ]]; then
      die "$what group must be root or $SERVICE_GROUP: $path"
    fi
    if (( (8#$mode & 0002) != 0 )); then die "$what must not be world-writable: $path"; fi
  fi
}

path_contains() {
  [[ $1 == "$2" || $1 == "$2/"* ]]
}

validate_distinct_state_folders() {
  local data_full=${NEWCFG[data_dir]} files_full=${NEWCFG[files_dir]-} secrets_full=${NEWCFG[secrets_dir]}
  if path_contains "$secrets_full" "$data_full" || path_contains "$data_full" "$secrets_full"; then
    die 'secrets_dir must be separate from data_dir and neither may contain the other.'
  fi
  if [[ -n $files_full ]] && { path_contains "$secrets_full" "$files_full" || path_contains "$files_full" "$secrets_full"; }; then
    die 'secrets_dir must be separate from files_dir and neither may contain the other.'
  fi
}

validate_admin_only_program_folder() {
  local path=$1 what=$2 owner group mode current segment rc
  if [[ -z $path ]]; then die "$what is needed."; fi
  if [[ $path != "$PROGRAM_DIR/"* ]]; then
    die "$what must be a folder inside $PROGRAM_DIR so no user can change what Strata loads or serves: $path"
  fi
  rc=0
  state_path_nosymlink_normalized "$path" || rc=$?
  if (( rc == 2 )); then die "$what cannot contain a symbolic link: $path"; fi
  if (( rc != 0 )); then die "$what must be a normalized full path without . or ..: $path"; fi
  local -a parts
  IFS=/ read -r -a parts <<< "${path#/}"
  current=''
  for segment in "${parts[@]}"; do
    current="$current/$segment"
    if [[ -L $current ]]; then die "$what cannot contain a symbolic link: $current"; fi
    if [[ -e $current ]]; then
      if [[ ! -d $current ]]; then die "$what path is not a folder: $current"; fi
      read -r owner group mode < <(stat -c '%u %g %a' -- "$current")
      if [[ $owner != 0 ]] || (( (8#$mode & 0022) != 0 )); then
        die "$what must be in a root-owned folder not writable by group or other: $current"
      fi
    fi
  done
}

# Copies the answered database and shared-Redis values into the configuration being built.
record_connection_answers() {
  if (( DB_ANSWERED )); then
    NEWCFG[db_host]=$DB_HOST
    NEWCFG[db_port]=$DB_PORT
    NEWCFG[db_user]=$DB_USER
    NEWCFG[db_password]=$DB_PASSWORD
    NEWCFG[db_sslmode]=$DB_SSLMODE
    NEWCFG[db_name]=$DB_NAME
    NEWCFG[dbfilter]=$DB_FILTER
    if (( LIST_DB )); then NEWCFG[list_db]=True; else NEWCFG[list_db]=False; fi
  fi
  if (( DO_REDIS )); then
    NEWCFG[redis_url]=$REDIS_URL
    NEWCFG[redis_user]=$REDIS_USER
    NEWCFG[redis_password]=$REDIS_PASSWORD
    NEWCFG[redis_ca_file]=$REDIS_CA_FILE
  fi
}

read_configuration_step() {
  local default_data default_files default_secrets default_addons default_client client_default
  local default_http_port port_text default_tls current_tls nonlocal tls_mode https
  local certificate certificate_key acme_directory acme_names acme_email acme_terms many
  local limit_time limit_memory cron_threads sentry monitor_url monitor_key monitor_name
  local env_tls
  if (( ! DB_ANSWERED )); then
    read_database_answers 0 0
    if (( ! EXISTING_CONFIG )); then
      warn 'No PostgreSQL role or database will be created by this run because step 1 was skipped.'
    fi
  fi

  ask_text 'HTTP listen interface (127.0.0.1 only local; 0.0.0.0 all interfaces)' "$(existing_value http_interface 127.0.0.1)" 0 0 0
  NEWCFG[http_interface]=$REPLY_VALUE
  if [[ ${NEWCFG[http_interface]} =~ [[:space:]] ]]; then die 'http_interface must not contain spaces.'; fi
  nonlocal=0
  if ! is_loopback_address "${NEWCFG[http_interface]}"; then nonlocal=1; fi
  port_text=$(existing_value http_port 8700)
  default_http_port=8700
  if [[ $port_text =~ ^[0-9]+$ ]] && (( 10#$port_text >= 1 && 10#$port_text <= 65535 )); then default_http_port=$((10#$port_text)); fi
  ask_whole_number 'HTTP port' "$default_http_port" 1 65535
  NEWCFG[http_port]=$REPLY_VALUE

  current_tls=none
  if [[ -n $(existing_value acme_directory '') ]]; then
    current_tls=acme
  elif [[ -n $(existing_value certificate '') ]]; then
    current_tls=certificate
  else
    env_tls=$(existing_value https False)
    case "${env_tls,,}" in true|yes|on|1) current_tls=own ;; esac
  fi
  default_tls=$current_tls
  if (( nonlocal )) && [[ $default_tls == none ]]; then default_tls=own; fi
  ask_choice 'HTTPS mode (none=plain HTTP on loopback, own=Strata certificate, certificate=provided pair, acme=ACME)' 'none own certificate acme' "$default_tls"
  tls_mode=$REPLY_VALUE
  if (( nonlocal )) && [[ $tls_mode == none ]]; then
    warn 'Strata encrypts non-loopback listeners even when https is false; choose own, certificate or acme.'
    ask_choice 'HTTPS mode' 'own certificate acme' own
    tls_mode=$REPLY_VALUE
  fi
  certificate=''
  certificate_key=''
  acme_directory=''
  acme_names=''
  acme_email=''
  acme_terms=''
  https=False
  case "$tls_mode" in
    own)
      https=True
      ;;
    certificate)
      https=True
      ask_text 'Certificate PEM file (full path)' "$(existing_value certificate '')" 0 0 1
      certificate=$REPLY_VALUE
      ask_text 'Certificate private key PEM file (full path)' "$(existing_value certificate_key '')" 0 0 1
      certificate_key=$REPLY_VALUE
      if [[ ! -f $certificate ]]; then die "Certificate file not found: $certificate"; fi
      if [[ ! -f $certificate_key ]]; then die "Certificate key file not found: $certificate_key"; fi
      ;;
    acme)
      if [[ -n $DB_FILTER ]]; then die 'ACME asks for one database; dbfilter cannot be combined with it.'; fi
      if (( ! nonlocal )); then die 'ACME needs a non-loopback http_interface so the certificate authority can reach the challenge port.'; fi
      https=True
      ask_text 'ACME directory HTTPS URL' "$(existing_value acme_directory 'https://acme-v02.api.letsencrypt.org/directory')" 0 0 0
      acme_directory=$REPLY_VALUE
      if [[ $acme_directory != https://* ]]; then die 'acme_directory must be an https:// URL.'; fi
      ask_text 'ACME names, comma-separated' "$(existing_value acme_names '')" 0 0 0
      acme_names=$REPLY_VALUE
      if [[ -z $acme_names ]]; then die 'acme_names is required for ACME.'; fi
      ask_text 'ACME contact email (may be blank)' "$(existing_value acme_email '')" 1 0 0
      acme_email=$REPLY_VALUE
      ask_text 'ACME terms URL you have read and agree to' "$(existing_value acme_agree_terms '')" 0 0 0
      acme_terms=$REPLY_VALUE
      if [[ $acme_terms != https://* ]]; then die 'acme_agree_terms must be the https:// URL of terms you have read.'; fi
      ;;
  esac

  default_data="$STATE_ROOT/data"
  ask_text 'Data folder' "$(existing_value data_dir "$default_data")" 0 0 1
  NEWCFG[data_dir]=$REPLY_VALUE
  validate_safe_state_folder "${NEWCFG[data_dir]}" 'data_dir'
  many=0
  if [[ -n $DB_FILTER ]]; then many=1; fi
  if (( many )); then
    printf 'files_dir is left blank because Strata forbids it with dbfilter.\n'
    NEWCFG[files_dir]=''
  else
    default_files=$(existing_value files_dir '')
    if [[ -z $default_files ]]; then default_files="$STATE_ROOT/files/$DB_NAME"; fi
    ask_text 'Files folder (type - to let Strata derive it from data_dir)' "$default_files" 0 1 1
    NEWCFG[files_dir]=$REPLY_VALUE
  fi
  default_secrets="$STATE_ROOT/secrets"
  ask_text 'Secrets key folder (secrets_dir)' "$(existing_value secrets_dir "$default_secrets")" 0 0 1
  NEWCFG[secrets_dir]=$REPLY_VALUE
  validate_safe_state_folder "${NEWCFG[files_dir]}" 'files_dir'
  validate_safe_state_folder "${NEWCFG[secrets_dir]}" 'secrets_dir'
  validate_distinct_state_folders
  default_addons="$PROGRAM_DIR/apps"
  ask_text 'Mounted apps folder (addons_path)' "$(existing_value addons_path "$default_addons")" 0 0 1
  NEWCFG[addons_path]=$REPLY_VALUE
  validate_admin_only_program_folder "${NEWCFG[addons_path]}" 'addons_path'
  default_client="$PROGRAM_DIR/client"
  if [[ -n $RELEASE_CLIENT_REL ]]; then default_client="$PROGRAM_DIR/$RELEASE_CLIENT_REL"; fi
  client_default=$(existing_value client_dir "$default_client")
  if (( DO_STRATA )); then client_default=$default_client; fi
  ask_text 'Built web client folder (client_dir)' "$client_default" 0 0 1
  NEWCFG[client_dir]=$REPLY_VALUE
  validate_admin_only_program_folder "${NEWCFG[client_dir]}" 'client_dir'

  ask_whole_number 'limit_time_real (seconds per request database statement; 0 = no limit)' "$(existing_value limit_time_real 120)" 0 86400
  limit_time=$REPLY_VALUE
  ask_whole_number 'limit_memory_mb (0 = no limit)' "$(existing_value limit_memory_mb 0)" 0 1048576
  limit_memory=$REPLY_VALUE
  ask_whole_number 'max_cron_threads (0 = none)' "$(existing_value max_cron_threads 2)" 0 64
  cron_threads=$REPLY_VALUE

  ask_secret_value 'Sentry DSN (hidden; optional)' "$(existing_value sentry_dsn '')" 0 1
  sentry=$REPLY_VALUE
  ask_text 'Monitor hub URL (blank disables)' "$(existing_value monitor_url '')" 1 1 0
  monitor_url=$REPLY_VALUE
  monitor_key=''
  monitor_name=''
  if [[ -n $monitor_url ]]; then
    if [[ $monitor_url =~ [[:space:]] ]]; then die 'monitor_url must not contain spaces.'; fi
    ask_secret_value 'Monitor hub report key (hidden)' "$(existing_value monitor_key '')" 32 0
    monitor_key=$REPLY_VALUE
    if [[ ! $monitor_key =~ ^[!-~]{32,512}$ ]]; then die 'monitor_key must be 32 to 512 printable ASCII characters without spaces.'; fi
    ask_text 'Monitor server name (optional)' "$(existing_value monitor_name '')" 1 0 0
    monitor_name=$REPLY_VALUE
    if [[ -n $monitor_name && ! $monitor_name =~ ^[A-Za-z0-9._-]{1,64}$ ]]; then
      die 'monitor_name must be 1 to 64 letters, digits, dots, underscores or hyphens.'
    fi
  fi

  record_connection_answers
  if (( ! DO_REDIS )); then
    NEWCFG[redis_url]=$(existing_value redis_url '')
    NEWCFG[redis_user]=$(existing_value redis_user '')
    NEWCFG[redis_password]=$(existing_value redis_password '')
    NEWCFG[redis_ca_file]=$(existing_value redis_ca_file '')
  fi
  NEWCFG[https]=$https
  NEWCFG[certificate]=$certificate
  NEWCFG[certificate_key]=$certificate_key
  NEWCFG[acme_directory]=$acme_directory
  NEWCFG[acme_names]=$acme_names
  NEWCFG[acme_email]=$acme_email
  NEWCFG[acme_agree_terms]=$acme_terms
  NEWCFG[limit_time_real]=$limit_time
  NEWCFG[limit_memory_mb]=$limit_memory
  NEWCFG[max_cron_threads]=$cron_threads
  NEWCFG[sentry_dsn]=$sentry
  NEWCFG[monitor_url]=$monitor_url
  NEWCFG[monitor_key]=$monitor_key
  NEWCFG[monitor_name]=$monitor_name
  CFG_BUILT=1

  CHANGE_ADMIN=1
  if [[ -n $EXISTING_ADMIN_HASH ]]; then
    ask_yes_no 'Change the master password (admin_passwd)?' 0
    if (( ! ANSWER )); then CHANGE_ADMIN=0; fi
  fi
  if (( CHANGE_ADMIN )); then
    ask_new_secret 'New master password for the database manager (hidden, at least 12 characters)' 12 1
    NEW_ADMIN_PASSWORD=$REPLY_VALUE
  fi
}

config_key_managed() {
  [[ -n ${MANAGED_KEYS[$1]+set} ]]
}

build_config_file() {
  # review: update preserves comments, other sections and settings this installer does not own; admin_passwd is changed only by Strata itself.
  # old-text output-file
  local old_text=$1 output=$2
  local line trimmed section key key_lower
  local options_index=-1 insert_at i
  local in_options=0 redis_used=0
  local -a out=()
  local -a add_lines=()
  local -a redis_keys=(redis_url redis_user redis_password redis_ca_file)
  local -A seen=()
  if [[ -n ${NEWCFG[redis_url]-} ]]; then redis_used=1; fi
  if (( redis_used )); then
    for key in "${redis_keys[@]}"; do
      if [[ -z ${NEWCFG[$key]+set} ]]; then NEWCFG[$key]=''; fi
    done
  fi
  if [[ -z $old_text ]]; then
    out+=('# Strata server settings written by installer/install.sh.')
    out+=('# Values are read by Strata.')
    out+=('[options]')
    for key in "${CONFIG_KEYS[@]}"; do
      if [[ $key == redis_* ]] && (( ! redis_used )); then continue; fi
      if [[ -n ${NEWCFG[$key]+set} ]]; then out+=("$key = ${NEWCFG[$key]-}"); fi
    done
    (umask 077; printf '%s\n' "${out[@]}" > "$output")
    return 0
  fi

  while IFS= read -r line || [[ -n $line ]]; do
    trimmed=$(trim "$line")
    if [[ $trimmed =~ ^\[(.+)\]$ ]]; then
      out+=("$line")
      section=$(trim "${BASH_REMATCH[1]}")
      in_options=0
      if [[ ${section,,} == options ]]; then in_options=1; fi
      if [[ ${section,,} == options && $options_index -lt 0 ]]; then
        options_index=$((${#out[@]} - 1))
      fi
      continue
    fi
    if (( in_options )) && [[ -n $trimmed && $trimmed != \#* && $trimmed != \;* ]] &&
       [[ $trimmed =~ ^([^=:]+)[[:space:]]*[=:][[:space:]]*(.*)$ ]]; then
      key=$(trim "${BASH_REMATCH[1]}")
      key_lower=${key,,}
      case "$key_lower" in
        redis_url|redis_user|redis_password|redis_ca_file)
          if (( redis_used )) && [[ -z ${seen[$key_lower]-} ]]; then
            out+=("$key_lower = ${NEWCFG[$key_lower]-}")
            seen[$key_lower]=1
          fi
          continue
          ;;
      esac
      if [[ -n ${NEWCFG[$key_lower]+set} ]] && config_key_managed "$key_lower"; then
        if [[ -z ${seen[$key_lower]-} ]]; then
          out+=("$key_lower = ${NEWCFG[$key_lower]-}")
          seen[$key_lower]=1
        fi
        continue
      fi
    fi
    out+=("$line")
  done < <(printf '%s' "$old_text")
  if (( options_index < 0 )); then
    out+=('[options]')
    options_index=$((${#out[@]} - 1))
  fi
  insert_at=${#out[@]}
  for ((i = options_index + 1; i < ${#out[@]}; i++)); do
    trimmed=$(trim "${out[$i]}")
    if [[ $trimmed =~ ^\[.+\]$ ]]; then insert_at=$i; break; fi
  done
  for key in "${CONFIG_KEYS[@]}"; do
    if [[ $key == redis_* ]] && (( ! redis_used )); then continue; fi
    if [[ -n ${NEWCFG[$key]+set} && -z ${seen[$key]-} ]]; then
      add_lines+=("$key = ${NEWCFG[$key]-}")
    fi
  done
  for line in "${add_lines[@]}"; do
    out=("${out[@]:0:$insert_at}" "$line" "${out[@]:$insert_at}")
    insert_at=$((insert_at + 1))
  done
  (umask 077; printf '%s\n' "${out[@]}" > "$output")
}

protect_config_file() {
  local file=$1 group=root mode=0600
  if (( HAS_SERVICE_ACCOUNT )); then group=$SERVICE_GROUP; mode=0640; fi
  if [[ -L $file ]]; then die "Refusing to change access on a symbolic link: $file"; fi
  chown -h root:"$group" -- "$file"
  chmod "$mode" -- "$file"
}

# Keeps the configuration this update replaces as a protected strata.conf.previous copy.
save_previous_configuration() {
  local previous="$CONFIG_PATH.previous" temp
  if [[ -L $previous ]]; then die "Refusing a symbolic-link previous configuration: $previous"; fi
  if [[ -e $previous && ! -f $previous ]]; then die "The previous configuration path is not a regular file: $previous"; fi
  temp="$CONFIG_DIR/strata.conf.previous.$$.$RANDOM"
  PREVIOUS_CONFIG_TEMP=$temp
  (umask 077; printf '%s' "$OLD_CONFIG_TEXT" > "$temp")
  protect_config_file "$temp"
  mv -f -- "$temp" "$previous"
  PREVIOUS_CONFIG_TEMP=''
  protect_config_file "$previous"
  add_change "Kept the previous configuration at $previous"
}

# ------------------------------ planning helpers ------------------------------

# Prints the main changes this run will make before the final confirmation.
show_plan_summary() {
  printf '\nPlanned changes:\n'
  if (( DO_POSTGRES )); then
    if (( PG_INSTALL )); then
      printf '  - PostgreSQL: install distribution packages and provision the role/database answers\n'
    else
      printf '  - PostgreSQL: provision the role/database answers on the existing server\n'
    fi
  else
    printf '  - PostgreSQL: leave as it is\n'
  fi
  if (( DO_REDIS )); then
    if (( REDIS_INSTALL )); then
      printf '  - Redis: install redis-server with a generated ACL user and write shared Redis settings\n'
    elif [[ -n $REDIS_URL ]]; then
      printf '  - Redis: write shared Redis settings for %s\n' "$REDIS_URL"
    else
      printf '  - Redis: leave shared Redis settings out of the configuration\n'
    fi
  else
    printf '  - Redis: leave as it is\n'
  fi
  if (( DO_STRATA )); then
    printf '  - Strata program: stage %s and replace %s\n' "$RELEASE_ROOT" "$PROGRAM_DIR"
  else
    printf '  - Strata program: leave as it is\n'
  fi
  if (( CONFIG_DIRTY )); then
    if (( EXISTING_CONFIG )); then
      printf '  - Configuration: write %s and keep the previous copy at %s.previous\n' "$CONFIG_PATH" "$CONFIG_PATH"
    else
      printf '  - Configuration: write %s\n' "$CONFIG_PATH"
    fi
  else
    printf '  - Configuration: leave as it is\n'
  fi
  if (( DO_SERVICE )); then
    if (( EXISTING_SERVICE && ! SERVICE_WAS_RUNNING )); then
      printf '  - Service: refresh %s and leave it stopped\n' "$SERVICE_NAME"
    elif (( EXISTING_SERVICE )); then
      printf '  - Service: stop, refresh and restart %s\n' "$SERVICE_NAME"
    else
      printf '  - Service: install and start %s\n' "$SERVICE_NAME"
    fi
  else
    printf '  - Service: leave as it is\n'
  fi
  if (( UPDATE && EXISTING_CONFIG && (DO_STRATA || DO_SERVICE) )); then
    printf '  - Database: take a pg_dump -Fc backup before switching\n'
  fi
}

show_confirmed_plan() {
  printf '\nThe installer is ready to apply the answers above.\n'
  show_plan_summary
  printf 'It will stop the Strata service during an update and may install the packages you approved.\n'
  ask_yes_no 'Apply these changes now?' 0
  if (( ! ANSWER )); then
    printf 'Cancelled. No changes were made.\n'
    exit 0
  fi
}

# ------------------------------ apply helpers ------------------------------

ensure_service_account() {
  # review: requires a system account with a nologin shell and a system group with no other members; creates only what is missing.
  local group_entry gid members user_entry uid primary shell groups member user_name
  local -a member_list
  if getent group "$SERVICE_GROUP" >/dev/null; then
    group_entry=$(getent group "$SERVICE_GROUP")
    IFS=: read -r _ _ gid members <<< "$group_entry"
    if [[ ! $gid =~ ^[0-9]+$ ]] || (( gid == 0 || gid >= 1000 )); then
      die "Existing group $SERVICE_GROUP is not a non-root system group; refusing to use it."
    fi
    if [[ -n $members ]]; then
      IFS=, read -r -a member_list <<< "$members"
      for member in "${member_list[@]}"; do
        if [[ $member != "$SERVICE_USER" ]]; then
          die "Existing group $SERVICE_GROUP has member $member; refusing to use it. Remove other members or the group."
        fi
      done
    fi
    while IFS=: read -r user_name _ _ primary _; do
      if [[ $primary == "$gid" && $user_name != "$SERVICE_USER" ]]; then
        die "Existing group $SERVICE_GROUP is the primary group of $user_name; refusing to use it."
      fi
    done < <(getent passwd)
  else
    groupadd --system "$SERVICE_GROUP"
    SERVICE_GROUP_CREATED=1
    add_change "Created system group $SERVICE_GROUP"
  fi
  if id -u "$SERVICE_USER" >/dev/null 2>&1; then
    user_entry=$(getent passwd "$SERVICE_USER")
    IFS=: read -r _ _ uid primary _ _ shell <<< "$user_entry"
    case "$shell" in
      /usr/sbin/nologin|/sbin/nologin|/bin/false|/usr/bin/false) ;;
      *) die "Existing user $SERVICE_USER has shell $shell, not a nologin shell; refusing to use it." ;;
    esac
    if [[ ! $uid =~ ^[0-9]+$ ]] || (( uid == 0 || uid >= 1000 )); then
      die "Existing user $SERVICE_USER is not a non-root system account; refusing to use it."
    fi
    gid=$(getent group "$SERVICE_GROUP" | cut -d: -f3)
    if [[ $primary != "$gid" ]]; then
      die "Existing user $SERVICE_USER has primary group $primary, not $SERVICE_GROUP; refusing to use it."
    fi
    groups=$(id -Gn "$SERVICE_USER" 2>/dev/null) || die "Could not inspect groups of $SERVICE_USER."
    if [[ $groups != "$SERVICE_GROUP" ]]; then
      die "Existing user $SERVICE_USER belongs to other groups: $groups; refusing to use it."
    fi
  else
    useradd --system --gid "$SERVICE_GROUP" --home-dir "$SERVICE_HOME" --no-create-home --shell /usr/sbin/nologin "$SERVICE_USER"
    SERVICE_ACCOUNT_CREATED=1
    add_change "Created system user $SERVICE_USER (no login shell)"
  fi
  HAS_SERVICE_ACCOUNT=1
}

ensure_plain_directory() {
  local path=$1 owner=$2 group=$3 mode=$4
  if [[ -L $path ]]; then die "Refusing a symbolic link folder: $path"; fi
  if [[ ! -d $path ]]; then
    install -d -m "$mode" -o "$owner" -g "$group" -- "$path"
    add_change "Created folder $path"
  fi
  if [[ -L $path || ! -d $path ]]; then die "Expected a real folder: $path"; fi
  chown -h "$owner:$group" -- "$path"
  chmod "$mode" -- "$path"
}

ensure_state_root_directory() {
  local group=root mode=0700 owner gid current_mode
  if (( HAS_SERVICE_ACCOUNT )); then group=$SERVICE_GROUP; mode=0750; fi
  if [[ -L $STATE_ROOT ]]; then die "Refusing a symbolic link state folder: $STATE_ROOT"; fi
  if [[ -e $STATE_ROOT && ! -d $STATE_ROOT ]]; then die "The state folder is not a directory: $STATE_ROOT"; fi
  if [[ ! -d $STATE_ROOT ]]; then
    install -d -m "$mode" -o root -g "$group" -- "$STATE_ROOT"
    add_change "Created folder $STATE_ROOT"
  fi
  if [[ -L $STATE_ROOT || ! -d $STATE_ROOT ]]; then die "Expected a real folder: $STATE_ROOT"; fi
  read -r owner gid current_mode < <(stat -c '%u %g %a' -- "$STATE_ROOT")
  if [[ $owner != 0 ]]; then die "The state folder must be owned by root: $STATE_ROOT"; fi
  chown -h root:"$group" -- "$STATE_ROOT"
  chmod "$mode" -- "$STATE_ROOT"
  add_change "Ensured $STATE_ROOT is owned by root:$group with mode $mode"
}

ensure_state_parents() {
  local path=$1 what=$2 current=$STATE_ROOT owner gid mode rel segment last i
  local parent_group=root
  if (( HAS_SERVICE_ACCOUNT )); then parent_group=$SERVICE_GROUP; fi
  rel=${path#"$STATE_ROOT"/}
  local -a parts
  IFS=/ read -r -a parts <<< "$rel"
  last=$((${#parts[@]} - 1))
  for ((i = 0; i < last; i++)); do
    current="$current/${parts[i]}"
    if [[ -L $current ]]; then die "$what cannot contain a symbolic link: $current"; fi
    if [[ ! -e $current ]]; then
      install -d -m 0750 -o root -g "$parent_group" -- "$current"
      add_change "Created root-owned parent folder $current"
    fi
    if [[ -L $current || ! -d $current ]]; then die "$what parent must be a real folder: $current"; fi
    read -r owner gid mode < <(stat -c '%u %g %a' -- "$current")
    if [[ $owner != 0 ]] || (( (8#$mode & 0022) != 0 )); then
      die "$what parent folder must be owned by root and not writable by group or other: $current"
    fi
  done
}

ensure_state_directory() {
  local path=$1 owner=$2 group=$3 mode=$4 what=$5
  validate_safe_state_folder "$path" "$what"
  ensure_state_parents "$path" "$what"
  if [[ -L $path ]]; then die "$what cannot be a symbolic link: $path"; fi
  if [[ ! -d $path ]]; then
    install -d -m "$mode" -o "$owner" -g "$group" -- "$path"
    add_change "Created folder $path"
  fi
  if [[ -L $path || ! -d $path ]]; then die "$what must be a real folder: $path"; fi
  chown -h "$owner:$group" -- "$path"
  chmod "$mode" -- "$path"
}

initialize_state_folders() {
  # review: only top state folders are adjusted; stored data, files and keys are never recursively chowned or chmodded.
  local account_owner=root account_group=root data_mode=0700 files_mode=0700 secrets_mode=0700
  if (( HAS_SERVICE_ACCOUNT )); then
    account_owner=$SERVICE_USER
    account_group=$SERVICE_GROUP
    data_mode=0750
    files_mode=0750
    secrets_mode=0700
  fi
  ensure_state_root_directory
  if (( HAS_SERVICE_ACCOUNT )); then
    ensure_state_directory "$SERVICE_HOME" "$SERVICE_USER" "$SERVICE_GROUP" 0700 'the service home folder'
    add_change "Ensured $SERVICE_HOME is owned by $SERVICE_USER:$SERVICE_GROUP with mode 0700"
  fi
  ensure_state_directory "${NEWCFG[data_dir]}" "$account_owner" "$account_group" "$data_mode" 'data_dir'
  add_change "Ensured ${NEWCFG[data_dir]} is owned by $account_owner:$account_group with mode $data_mode"
  if [[ -n ${NEWCFG[files_dir]} && ${NEWCFG[files_dir]} != "${NEWCFG[data_dir]}" ]]; then
    ensure_state_directory "${NEWCFG[files_dir]}" "$account_owner" "$account_group" "$files_mode" 'files_dir'
    add_change "Ensured ${NEWCFG[files_dir]} is owned by $account_owner:$account_group with mode $files_mode"
  fi
  ensure_state_directory "${NEWCFG[secrets_dir]}" "$account_owner" "$account_group" "$secrets_mode" 'secrets_dir'
  add_change "Ensured ${NEWCFG[secrets_dir]} is owned by $account_owner:$account_group with mode $secrets_mode"
  local group=root mode=0700
  if (( HAS_SERVICE_ACCOUNT )); then group=$SERVICE_GROUP; mode=0750; fi
  ensure_plain_directory "$CONFIG_DIR" root "$group" "$mode"
  add_change "Ensured $CONFIG_DIR is owned by root:$group with mode $mode"
}

apt_update_once() {
  if (( ! APT_UPDATED )); then
    DEBIAN_FRONTEND=noninteractive apt-get update
    APT_UPDATED=1
    add_change 'Refreshed apt package lists'
  fi
}

run_psql_peer() {
  local sql=$1 database=${2:-postgres} output status errfile error_text
  errfile=$(mktemp) || die 'Could not create a temporary file for psql errors.'
  PSQL_ERR_FILE=$errfile
  if output=$( cd / && printf '%s\n' "$sql" | (
      export PGSSLMODE="$DB_SSLMODE"
      exec runuser -u postgres -- "$PSQL_BIN" -X -w -q -t -A -v ON_ERROR_STOP=1 -p "$DB_PORT" -d "$database"
    ) 2>"$errfile"); then
    status=0
  else
    status=$?
  fi
  error_text=$(cat "$errfile" 2>/dev/null || true)
  rm -f -- "$errfile"
  PSQL_ERR_FILE=''
  PSQL_OUT=$output
  PSQL_ERR=$error_text
  return "$status"
}

run_psql() {
  local user=$1 password=$2 database=$3 sql=$4 sslmode=${5:-$DB_SSLMODE} host=${6:-$DB_HOST} port=${7:-$DB_PORT} output status errfile error_text
  if [[ -z $sslmode ]]; then die 'A PostgreSQL SSL mode is needed for every psql connection.'; fi
  errfile=$(mktemp) || die 'Could not create a temporary file for psql errors.'
  PSQL_ERR_FILE=$errfile
  if output=$( cd / && printf '%s\n' "$sql" | (
      export PGCONNECT_TIMEOUT=10 PGSSLMODE="$sslmode"
      if [[ -n $password ]]; then export PGPASSWORD="$password"; else unset PGPASSWORD; fi
      exec "$PSQL_BIN" -X -w -q -t -A -v ON_ERROR_STOP=1 --host="$host" --port="$port" --username="$user" --dbname="$database"
    ) 2>"$errfile"); then
    status=0
  else
    status=$?
  fi
  error_text=$(cat "$errfile" 2>/dev/null || true)
  rm -f -- "$errfile"
  PSQL_ERR_FILE=''
  if [[ -n $password ]]; then
    output=${output//"$password"/[redacted]}
    error_text=${error_text//"$password"/[redacted]}
  fi
  PSQL_OUT=$output
  PSQL_ERR=$error_text
  return "$status"
}

redact_text() {
  local text=$1 secret=$2
  if [[ -n $secret ]]; then printf '%s' "${text//"$secret"/[redacted]}"; else printf '%s' "$text"; fi
}

run_postgres_admin() {
  local database=$1 sql=$2
  if (( PG_INSTALL )); then
    run_psql_peer "$sql" "$database"
  else
    run_psql "$PG_ADMIN_USER" "$PG_ADMIN_PASSWORD" "$database" "$sql" "$DB_SSLMODE"
  fi
}

postgres_admin_error() {
  if (( PG_INSTALL )); then
    redact_text "$PSQL_ERR" "$DB_PASSWORD"
  else
    redact_text "$(redact_text "$PSQL_ERR" "$DB_PASSWORD")" "$PG_ADMIN_PASSWORD"
  fi
}

invoke_postgres_step() {
  # review: provisioning SQL creates a LOGIN role and a database owned by it; CREATEDB only when dbfilter or list_db needs it; an existing role or database is never altered.
  if (( PG_INSTALL )); then
    apt_update_once
    DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends postgresql postgresql-client
    add_change 'Installed PostgreSQL and PostgreSQL client packages with apt'
    if command -v systemctl >/dev/null 2>&1; then
      systemctl enable --now postgresql
      add_change 'Enabled and started the distribution postgresql service'
    fi
    local attempt=0
    while ! pg_isready -q -p "$DB_PORT" >/dev/null 2>&1; do
      attempt=$((attempt + 1))
      if (( attempt >= 30 )); then die 'PostgreSQL did not become ready on its local socket.'; fi
      sleep 1
    done
  fi
  PSQL_BIN=$(command -v psql || true)
  if [[ -z $PSQL_BIN ]]; then die 'psql was not found. Install PostgreSQL client tools and rerun.'; fi

  local need_createdb=0 expected_createdb=f
  if [[ -n $DB_FILTER || $LIST_DB == 1 ]]; then need_createdb=1; expected_createdb=t; fi
  local role_sql role_line rname rsuper rcreatedb rlogin rcreaterole rreplication rbypassrls sql
  local quoted_user user_literal verifier verifier_literal quoted_db db_literal
  quote_identifier "$DB_USER"
  quoted_user=$REPLY_VALUE
  quote_sql_literal "$DB_USER"
  user_literal=$REPLY_VALUE
  role_sql="SELECT rolname, rolsuper, rolcreatedb, rolcanlogin, rolcreaterole, rolreplication, rolbypassrls FROM pg_roles WHERE rolname = $user_literal;"
  if ! run_postgres_admin postgres "$role_sql"; then die "Could not inspect PostgreSQL roles: $(postgres_admin_error)"; fi
  role_line=$(printf '%s\n' "$PSQL_OUT" | awk 'NF { print; exit }')
  if [[ -z $role_line ]]; then
    make_scram_verifier "$DB_PASSWORD"
    verifier=$REPLY_VALUE
    quote_sql_literal "$verifier"
    verifier_literal=$REPLY_VALUE
    sql="CREATE ROLE $quoted_user LOGIN"
    if (( need_createdb )); then sql="$sql CREATEDB"; fi
    sql="$sql NOSUPERUSER NOCREATEROLE NOREPLICATION NOBYPASSRLS PASSWORD $verifier_literal;"
    if ! run_postgres_admin postgres "$sql"; then die "Could not create PostgreSQL role $DB_USER: $(postgres_admin_error)"; fi
    if (( need_createdb )); then
      add_change "Created PostgreSQL role $DB_USER (LOGIN CREATEDB NOSUPERUSER NOCREATEROLE NOREPLICATION NOBYPASSRLS)"
    else
      add_change "Created PostgreSQL role $DB_USER (LOGIN NOCREATEDB NOSUPERUSER NOCREATEROLE NOREPLICATION NOBYPASSRLS)"
    fi
  else
    IFS='|' read -r rname rsuper rcreatedb rlogin rcreaterole rreplication rbypassrls <<< "$role_line"
    if [[ $rsuper != f || $rcreatedb != "$expected_createdb" || $rlogin != t || $rcreaterole != f || $rreplication != f || $rbypassrls != f ]]; then
      die "PostgreSQL role $DB_USER already exists but is not LOGIN with the needed CREATEDB setting and without superuser, CREATEROLE, REPLICATION or BYPASSRLS. Left unchanged; fix it manually or choose another db_user."
    fi
    local member_sql unsafe
    member_sql="WITH RECURSIVE MemberRoles(roleid) AS (
    SELECT m.roleid FROM pg_auth_members m
    WHERE m.member = (SELECT oid FROM pg_roles WHERE rolname = $user_literal)
    UNION
    SELECT m.roleid FROM pg_auth_members m JOIN MemberRoles x ON m.member = x.roleid
)
SELECT g.rolname FROM pg_roles g JOIN MemberRoles x ON g.oid = x.roleid
WHERE g.rolname LIKE 'pg\_%' OR g.rolsuper OR g.rolcreaterole OR g.rolcreatedb OR g.rolreplication OR g.rolbypassrls
ORDER BY g.rolname;"
    if ! run_postgres_admin postgres "$member_sql"; then die "Could not inspect PostgreSQL role memberships: $(postgres_admin_error)"; fi
    unsafe=$(printf '%s\n' "$PSQL_OUT" | awk 'NF { print }' | paste -sd, -)
    if [[ -n $unsafe ]]; then
      die "PostgreSQL role $DB_USER is a member of privileged or predefined role(s): $unsafe. Left unchanged; remove those memberships or choose another db_user."
    fi
  fi

  if [[ -z $DB_FILTER ]]; then
    local db_sql owner create_db_sql
    quote_identifier "$DB_NAME"
    quoted_db=$REPLY_VALUE
    quote_sql_literal "$DB_NAME"
    db_literal=$REPLY_VALUE
    db_sql="SELECT pg_get_userbyid(datdba) FROM pg_database WHERE datname = $db_literal;"
    if ! run_postgres_admin postgres "$db_sql"; then die "Could not inspect PostgreSQL databases: $(postgres_admin_error)"; fi
    owner=$(printf '%s\n' "$PSQL_OUT" | awk 'NF { print; exit }')
    if [[ -z $owner ]]; then
      create_db_sql="CREATE DATABASE $quoted_db OWNER $quoted_user ENCODING 'UTF8' TEMPLATE template0;"
      if ! run_postgres_admin postgres "$create_db_sql"; then die "Could not create PostgreSQL database $DB_NAME: $(postgres_admin_error)"; fi
      if ! run_postgres_admin postgres "REVOKE CONNECT ON DATABASE $quoted_db FROM PUBLIC;"; then
        die "Could not revoke PUBLIC CONNECT on the new database: $(postgres_admin_error)"
      fi
      if ! run_postgres_admin "$DB_NAME" "REVOKE CREATE ON SCHEMA public FROM PUBLIC; ALTER SCHEMA public OWNER TO $quoted_user;"; then
        die "Could not restrict the new database's public schema: $(postgres_admin_error)"
      fi
      add_change "Created PostgreSQL database $DB_NAME owned by $DB_USER, with PUBLIC CONNECT and public-schema CREATE revoked"
    elif [[ $owner != "$DB_USER" ]]; then
      die "PostgreSQL database $DB_NAME already exists and is owned by $owner, not $DB_USER. Left unchanged."
    fi
  fi

  local check_db=postgres
  if [[ -z $DB_FILTER ]]; then check_db=$DB_NAME; fi
  if ! run_psql "$DB_USER" "$DB_PASSWORD" "$check_db" 'SELECT 1;' "$DB_SSLMODE"; then
    die "The PostgreSQL role $DB_USER could not connect with the supplied password/database settings: $(redact_text "$PSQL_ERR" "$DB_PASSWORD")"
  fi
  if [[ $(trim "$PSQL_OUT") != 1 ]]; then
    die "The PostgreSQL role $DB_USER connection check did not answer as expected."
  fi
  add_change "Verified PostgreSQL connection as non-superuser role $DB_USER"
}

redis_config_can_be_set() {
  local acl_count
  if [[ ! -e $REDIS_CONFIG ]]; then return 0; fi
  if [[ -L $REDIS_CONFIG || ! -f $REDIS_CONFIG ]]; then return 1; fi
  acl_count=$(grep -Ec '^[[:space:]]*aclfile[[:space:]]' -- "$REDIS_CONFIG" || true)
  if (( acl_count > 0 )); then
    if (( acl_count == 1 )) && grep -Eq "^[[:space:]]*aclfile[[:space:]]+${REDIS_ACL_FILE}[[:space:]]*$" -- "$REDIS_CONFIG"; then
      return 0
    fi
    return 1
  fi
  if grep -Eq '^[[:space:]]*user[[:space:]]' -- "$REDIS_CONFIG"; then return 1; fi
  return 0
}

configure_redis_acl() {
  local user=$1 password=$2 hash temp
  if [[ ! $user =~ ^[A-Za-z0-9._-]{1,64}$ ]]; then die "Redis ACL user name is not valid: $user"; fi
  if ! getent group redis >/dev/null; then die 'The redis-server package did not create the redis group.'; fi
  if ! command -v sha256sum >/dev/null 2>&1; then die 'sha256sum is needed to configure Redis.'; fi
  if [[ -L $REDIS_ACL_FILE || -L $REDIS_CONFIG || ! -f $REDIS_CONFIG ]]; then
    die "Refusing to replace Redis configuration that is a symbolic link or missing: $REDIS_CONFIG"
  fi
  redis_config_can_be_set || die "The existing $REDIS_CONFIG defines other users or an aclfile; refusing to overwrite them."
  hash=$(printf '%s' "$password" | sha256sum | awk '{print $1}') || die 'Could not hash the generated Redis password.'
  if [[ ! $hash =~ ^[0-9a-f]{64}$ ]]; then die 'Could not hash the generated Redis password.'; fi
  temp="$REDIS_ACL_FILE.new.$$"
  REDIS_ACL_TEMP=$temp
  if ! (umask 077; printf 'user default off\nuser %s on #%s ~* &* +@all\n' "$user" "$hash" > "$temp"); then
    rm -f -- "$temp" 2>/dev/null || true
    REDIS_ACL_TEMP=''
    die "Could not write the Redis ACL file $REDIS_ACL_FILE."
  fi
  if ! chown -h root:redis -- "$temp" || ! chmod 0640 -- "$temp" || ! mv -f -- "$temp" "$REDIS_ACL_FILE"; then
    rm -f -- "$temp" 2>/dev/null || true
    REDIS_ACL_TEMP=''
    die "Could not install the Redis ACL file $REDIS_ACL_FILE."
  fi
  REDIS_ACL_TEMP=''
  if ! grep -Eq "^[[:space:]]*aclfile[[:space:]]+${REDIS_ACL_FILE}[[:space:]]*$" -- "$REDIS_CONFIG"; then
    if ! printf '\n# Strata installer: authenticate Redis clients with the dedicated ACL user.\naclfile %s\n' "$REDIS_ACL_FILE" >> "$REDIS_CONFIG"; then
      die "Could not add aclfile to $REDIS_CONFIG."
    fi
  fi
  add_change "Configured Redis ACL user $user with a generated password (default user disabled)"
}

invoke_redis_step() {
  if (( REDIS_INSTALL )); then
    apt_update_once
    local candidate candidate_major
    candidate=$(apt-cache policy redis-server 2>/dev/null | awk '/Candidate:/ { print $2; exit }' || true)
    candidate_major=${candidate%%.*}
    if [[ $candidate_major =~ ^[0-9]+$ ]] && (( candidate_major < 6 )); then
      die 'Redis 6 or newer is needed for an ACL user with a password; refusing to install an older unauthenticated Redis.'
    fi
    DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends redis-server
    add_change 'Installed redis-server package with apt'
    if command -v systemctl >/dev/null 2>&1; then systemctl stop redis-server >/dev/null 2>&1 || true; fi
    local redis_major
    redis_major=$(redis-server --version 2>/dev/null | sed -n 's/.*v=\([0-9][0-9]*\)\..*/\1/p' | head -n 1 || true)
    if [[ -z $redis_major ]] || (( redis_major < 6 )); then
      die 'Redis 6 or newer is needed for an ACL user with a password; refusing to leave the installed Redis unauthenticated.'
    fi
    configure_redis_acl "$REDIS_USER" "$REDIS_PASSWORD"
    if command -v systemctl >/dev/null 2>&1; then
      systemctl enable redis-server
      systemctl restart redis-server
      local attempt=0
      while ! systemctl is-active --quiet redis-server; do
        attempt=$((attempt + 1))
        if (( attempt >= 30 )); then die 'redis-server did not become active with its ACL configuration.'; fi
        sleep 0.5
      done
      add_change 'Enabled and restarted the distribution redis-server service with the ACL file'
    fi
    if command -v redis-cli >/dev/null 2>&1; then
      if ! ( export REDISCLI_AUTH="$REDIS_PASSWORD"; redis-cli -h 127.0.0.1 -p 6379 --user "$REDIS_USER" ping 2>/dev/null ) | grep -qx PONG; then
        die 'The generated Redis ACL user could not ping the local Redis server.'
      fi
      local publish_reply
      if ! publish_reply=$( ( export REDISCLI_AUTH="$REDIS_PASSWORD"; redis-cli -h 127.0.0.1 -p 6379 --user "$REDIS_USER" PUBLISH strata-installer-check x ) 2>/dev/null ) || [[ ! $publish_reply =~ ^[0-9]+$ ]]; then
        die 'The generated Redis ACL user could not publish to channels on the local Redis server.'
      fi
    fi
  fi
  if [[ -n $REDIS_URL ]]; then
    add_change "Redis: wrote shared Redis settings for $REDIS_URL to strata.conf; nothing contacted"
  else
    add_change 'Redis: shared Redis settings left out of strata.conf; nothing contacted'
  fi
}

# Removes an installer-made program copy after checking it is a real root-owned folder.
remove_program_copy() {
  local path=$1 owner
  if [[ ! -e $path && ! -L $path ]]; then return 0; fi
  if [[ -L $path || ! -d $path ]]; then warn "Refusing to remove a program folder that is not a real folder: $path"; return 1; fi
  read -r owner < <(stat -c '%u' -- "$path")
  if [[ $owner != 0 ]]; then warn "Refusing to remove a program folder not owned by root: $path"; return 1; fi
  rm -rf -- "$path"
}

copy_release_to_staging() {
  local stamp stage group=root rel parent hash type owner file_group mode links stale
  if (( HAS_SERVICE_ACCOUNT )); then group=$SERVICE_GROUP; fi
  stamp="$(date -u +%Y%m%d%H%M%S).$$.$RANDOM"
  stage="$PROGRAM_PARENT/program.new.$stamp"
  ensure_plain_directory "$PROGRAM_PARENT" root "$group" 0750
  for stale in "$PROGRAM_PARENT"/program.new.* "$PROGRAM_PARENT"/program.failed.*; do
    [[ -e $stale || -L $stale ]] || continue
    remove_program_copy "$stale" || die "Could not remove stale program folder: $stale"
    add_change "Removed stale program folder $stale"
  done
  install -d -m 0750 -o root -g "$group" -- "$stage"
  STAGED_PROGRAM=$stage
  for rel in "${RELEASE_FILES[@]}"; do
    if [[ ! -f "$RELEASE_ROOT/$rel" || -L "$RELEASE_ROOT/$rel" ]]; then
      die "Release file disappeared or became a symbolic link: $RELEASE_ROOT/$rel"
    fi
    parent=${rel%/*}
    if [[ $parent != "$rel" ]]; then
      install -d -m 0750 -o root -g "$group" -- "$stage/$parent"
    fi
    cp -a -- "$RELEASE_ROOT/$rel" "$stage/$rel"
    if [[ -L $stage/$rel || ! -f $stage/$rel ]]; then
      die "Staged release entry is not a regular file: $stage/$rel"
    fi
    IFS='|' read -r type owner file_group mode links < <(stat -c '%F|%u|%g|%a|%h' -- "$stage/$rel")
    if [[ $type != 'regular file' || $links != 1 ]]; then
      die "Staged release entry has an unexpected type or more than one hard link: $stage/$rel"
    fi
    hash=$(sha256sum -- "$stage/$rel" | awk '{print $1}') || die "Could not hash staged file $rel."
    if [[ ${hash,,} != "${RELEASE_HASHES[$rel]}" ]]; then
      die "Staged release file $rel does not match its SHA-256."
    fi
  done
  chown -Rh root:"$group" -- "$stage"
  chmod -R u=rwX,g=rX,o= -- "$stage"
  chmod 0750 -- "$stage/strata"
  add_change "Staged Strata release from $RELEASE_ROOT at $stage"
}

validate_secure_root_executable() {
  local exe=$1 what=$2 type owner group mode links
  validate_root_only_ancestors "$exe" "$what"
  if [[ -L $exe || ! -f $exe ]]; then die "$what is not a regular file: $exe"; fi
  IFS='|' read -r type owner group mode links < <(stat -c '%F|%u|%g|%a|%h' -- "$exe")
  if [[ $type != 'regular file' || $links != 1 ]]; then
    die "$what has an unexpected type or more than one hard link: $exe"
  fi
  if [[ ! -x $exe ]]; then die "$what is not executable: $exe"; fi
}

new_prepared_configuration() {
  local old_text='' temp group=root mode=0600 exe
  if (( EXISTING_CONFIG )); then old_text=$(cat "$CONFIG_PATH"; printf x); old_text=${old_text%x}; fi
  if (( ! CFG_BUILT )); then
    local key fallback
    NEWCFG=()
    for key in "${CONFIG_KEYS[@]}"; do NEWCFG[$key]=$(existing_value "$key" ''); done
    if [[ -z ${NEWCFG[data_dir]} ]]; then NEWCFG[data_dir]="$STATE_ROOT/data"; fi
    if [[ -z ${NEWCFG[secrets_dir]} ]]; then NEWCFG[secrets_dir]="$STATE_ROOT/secrets"; fi
    CFG_BUILT=1
  fi
  record_connection_answers
  temp="$CONFIG_DIR/strata.conf.new.$$.$RANDOM"
  TEMP_CONFIG=$temp
  build_config_file "$old_text" "$temp"
  if (( HAS_SERVICE_ACCOUNT )); then group=$SERVICE_GROUP; mode=0640; fi
  chown root:"$group" -- "$temp"
  chmod "$mode" -- "$temp"
  if (( CHANGE_ADMIN )); then
    exe="$PROGRAM_DIR/strata"
    if [[ -n $STAGED_PROGRAM ]]; then exe="$STAGED_PROGRAM/strata"; fi
    validate_secure_root_executable "$exe" 'Strata executable used by master-password'
    local sealed status
    if sealed=$(printf '%s\n%s\n' "$NEW_ADMIN_PASSWORD" "$NEW_ADMIN_PASSWORD" | "$exe" master-password -c "$temp" 2>&1); then
      status=0
    else
      status=$?
    fi
    if (( status != 0 )); then
      die "strata master-password failed: $(redact_text "$sealed" "$NEW_ADMIN_PASSWORD")"
    fi
    chown root:"$group" -- "$temp"
    chmod "$mode" -- "$temp"
  fi
}

stop_strata_service() {
  # review: systemd sends SIGTERM and waits; rollback restarts the old unit if replacement fails.
  if [[ ! -f $UNIT_PATH ]] && ! systemctl is-active --quiet "$SERVICE_NAME" 2>/dev/null; then return 0; fi
  if systemctl is-active --quiet "$SERVICE_NAME" 2>/dev/null; then
    systemctl stop "$SERVICE_NAME"
    SERVICE_TOUCHED=1
    local attempt=0
    while systemctl is-active --quiet "$SERVICE_NAME" 2>/dev/null; do
      attempt=$((attempt + 1))
      if (( attempt >= 40 )); then die "The systemd unit $SERVICE_NAME did not stop."; fi
      sleep 0.5
    done
  fi
}

start_strata_service() {
  MIGRATION_MAY_HAVE_RUN=1
  systemctl start "$SERVICE_NAME"
  SERVICE_TOUCHED=1
  local attempt=0
  while ! systemctl is-active --quiet "$SERVICE_NAME"; do
    attempt=$((attempt + 1))
    if (( attempt >= 40 )); then die "systemd unit $SERVICE_NAME did not become active."; fi
    sleep 0.5
  done
  # review: a fixed short grace is the only liveness check available without a health endpoint; systemd still restarts on later failure.
  sleep 4
  if ! systemctl is-active --quiet "$SERVICE_NAME"; then
    die "systemd unit $SERVICE_NAME exited shortly after starting."
  fi
}

effective_setting() {
  local key=$1 fallback=${2-}
  if [[ -n ${NEWCFG[$key]+set} ]]; then
    printf '%s' "${NEWCFG[$key]}"
  else
    existing_value "$key" "$fallback"
  fi
}

register_strata_service() {
  # review: strict systemd hardening; CAP_NET_BIND_SERVICE is granted only for a low HTTP or ACME port; the unit is refreshed on update.
  local temp="$UNIT_PATH.new.$$.$RANDOM" needs_bind=0 port acme_directory acme_port
  UNIT_TEMP=$temp
  if [[ -L $UNIT_PATH ]]; then die "Refusing to replace a symbolic-link systemd unit: $UNIT_PATH"; fi
  if [[ -f $UNIT_PATH ]]; then
    OLD_UNIT_TEXT=$(cat "$UNIT_PATH"; printf x)
    OLD_UNIT_TEXT=${OLD_UNIT_TEXT%x}
    HAD_OLD_UNIT=1
  else
    OLD_UNIT_TEXT=''
    HAD_OLD_UNIT=0
  fi
  port=$(effective_setting http_port 8700)
  if [[ $port =~ ^[0-9]+$ ]] && (( 10#$port < 1024 )); then needs_bind=1; fi
  acme_directory=$(effective_setting acme_directory '')
  if [[ -n $acme_directory ]]; then
    acme_port=$(existing_value acme_http_port 80)
    if [[ ! $acme_port =~ ^[0-9]+$ ]] || (( 10#$acme_port < 1024 )); then needs_bind=1; fi
  fi
  cat > "$temp" <<EOF
[Unit]
Description=Strata server
Wants=network-online.target
After=network-online.target postgresql.service

[Service]
Type=simple
User=$SERVICE_USER
Group=$SERVICE_GROUP
WorkingDirectory=$STATE_ROOT
Environment=HOME=$SERVICE_HOME
ExecStart=$PROGRAM_DIR/strata serve -c $CONFIG_PATH
Restart=on-failure
RestartSec=5
UMask=0077
NoNewPrivileges=true
PrivateTmp=true
PrivateDevices=true
ProtectHome=true
ProtectSystem=strict
ReadWritePaths=$STATE_ROOT
ProtectKernelTunables=true
ProtectKernelModules=true
ProtectKernelLogs=true
ProtectControlGroups=true
ProtectProc=invisible
RestrictNamespaces=true
RestrictAddressFamilies=AF_UNIX AF_INET AF_INET6
RestrictSUIDSGID=true
LockPersonality=true
SystemCallFilter=@system-service
SystemCallArchitectures=native
$(if (( needs_bind )); then printf 'AmbientCapabilities=CAP_NET_BIND_SERVICE\nCapabilityBoundingSet=CAP_NET_BIND_SERVICE'; else printf 'CapabilityBoundingSet='; fi)

[Install]
WantedBy=multi-user.target
EOF
  chown -h root:root -- "$temp"
  chmod 0644 -- "$temp"
  mv -f -- "$temp" "$UNIT_PATH"
  UNIT_TEMP=''
  if (( ! EXISTING_SERVICE )); then
    SERVICE_REGISTERED_THIS_RUN=1
  else
    UNIT_APPLIED=1
  fi
  systemctl daemon-reload
  if (( ! EXISTING_SERVICE )); then
    systemctl enable "$SERVICE_NAME"
    add_change "Installed and enabled systemd unit $UNIT_PATH (User=$SERVICE_USER, Restart=on-failure)"
  else
    add_change "Refreshed systemd unit $UNIT_PATH (User=$SERVICE_USER, Restart=on-failure)"
  fi
}

switch_program_files() {
  local rollback
  if [[ -z $STAGED_PROGRAM || ! -d $STAGED_PROGRAM ]]; then die 'No staged Strata release is available.'; fi
  rollback="$PROGRAM_DIR.rollback.$(date -u +%Y%m%d%H%M%S).$$.$RANDOM"
  PROGRAM_HAD_OLD=0
  if [[ -d $PROGRAM_DIR ]]; then
    mv -- "$PROGRAM_DIR" "$rollback"
    PROGRAM_HAD_OLD=1
    PROGRAM_SWITCH=1
    PROGRAM_ROLLBACK=$rollback
    add_change "Moved the active Strata program aside to $rollback"
  else
    PROGRAM_SWITCH=1
    PROGRAM_ROLLBACK=$rollback
  fi
  mv -- "$STAGED_PROGRAM" "$PROGRAM_DIR"
  STAGED_PROGRAM=''
  add_change "Activated Strata program at $PROGRAM_DIR"
}

switch_configuration() {
  if [[ -z $TEMP_CONFIG || ! -f $TEMP_CONFIG ]]; then die 'Prepared configuration is missing.'; fi
  HAD_OLD_CONFIG=0
  if [[ -f $CONFIG_PATH ]]; then
    OLD_CONFIG_TEXT=$(cat "$CONFIG_PATH"; printf x)
    OLD_CONFIG_TEXT=${OLD_CONFIG_TEXT%x}
    HAD_OLD_CONFIG=1
    save_previous_configuration
  fi
  mv -f -- "$TEMP_CONFIG" "$CONFIG_PATH"
  CONFIG_APPLIED=1
  protect_config_file "$CONFIG_PATH"
  TEMP_CONFIG=''
  add_change "Wrote Strata configuration at $CONFIG_PATH (owner root, group $(if (( HAS_SERVICE_ACCOUNT )); then printf '%s' "$SERVICE_GROUP"; else printf root; fi), mode $(if (( HAS_SERVICE_ACCOUNT )); then printf 0640; else printf 0600; fi))"
}

invoke_explicit_upgrade() {
  # review: prepare-database is Strata's internal one-shot open/install/upgrade command; confirm it is intended for installer use.
  if [[ -z $UPGRADE_APPS ]]; then return 0; fi
  if [[ ! -x "$PROGRAM_DIR/strata" ]]; then die 'Strata executable is missing for --upgrade.'; fi
  MIGRATION_MAY_HAVE_RUN=1
  local output status
  if (( HAS_SERVICE_ACCOUNT )); then
    if output=$(cd "$STATE_ROOT" && printf '{}\n' | runuser -u "$SERVICE_USER" -- env HOME="$SERVICE_HOME" \
      "$PROGRAM_DIR/strata" prepare-database -c "$CONFIG_PATH" --upgrade "$UPGRADE_APPS" 2>&1); then
      status=0
    else
      status=$?
    fi
  else
    if output=$(cd "$STATE_ROOT" && printf '{}\n' | "$PROGRAM_DIR/strata" prepare-database -c "$CONFIG_PATH" --upgrade "$UPGRADE_APPS" 2>&1); then
      status=0
    else
      status=$?
    fi
  fi
  if (( status != 0 )); then die "strata prepare-database --upgrade failed: $output"; fi
  add_change "Ran strata prepare-database --upgrade for apps: $UPGRADE_APPS"
}

validate_plan_mount_folders() {
  local addons client
  addons=$(effective_setting addons_path "$PROGRAM_DIR/apps")
  client=$(effective_setting client_dir "$PROGRAM_DIR/client")
  validate_admin_only_program_folder "$addons" 'addons_path'
  validate_admin_only_program_folder "$client" 'client_dir'
}

backup_databases() {
  local db_host db_port db_user db_pass db_ssl db_name db_filter pg_dump out safe stamp errfile status error_text
  local owner group mode user_literal list_sql db
  local -a dbs=()
  db_host=$(effective_setting db_host localhost)
  db_port=$(effective_setting db_port 5432)
  db_user=$(effective_setting db_user '')
  db_pass=$(effective_setting db_password '')
  db_ssl=$(effective_setting db_sslmode '')
  db_name=$(effective_setting db_name '')
  db_filter=$(effective_setting dbfilter '')
  if [[ -z $db_user || ( -z $db_name && -z $db_filter ) ]]; then
    warn 'No PostgreSQL database is configured for the existing installation; no backup was taken.'
    return 0
  fi
  if [[ -z $db_ssl ]]; then db_ssl=$(default_sslmode_for_host "$db_host" ''); fi
  validate_database_name "$db_user" 'The Strata PostgreSQL user'
  if [[ -n $db_name ]]; then validate_database_name "$db_name" 'db_name'; fi
  pg_dump=$(command -v pg_dump || true)
  if [[ -z $pg_dump ]]; then
    die 'pg_dump is needed to back up the database before an update. Install postgresql-client and rerun.'
  fi
  if [[ -z $db_filter ]]; then
    dbs=("$db_name")
  else
    quote_sql_literal "$db_user"
    user_literal=$REPLY_VALUE
    list_sql="SELECT datname FROM pg_database WHERE datallowconn AND NOT datistemplate AND pg_get_userbyid(datdba) = $user_literal ORDER BY datname;"
    if ! run_psql "$db_user" "$db_pass" postgres "$list_sql" "$db_ssl" "$db_host" "$db_port"; then
      die "Could not list databases for the required backup: $(redact_text "$PSQL_ERR" "$db_pass")"
    fi
    mapfile -t dbs < <(printf '%s\n' "$PSQL_OUT" | awk 'NF { print }')
  fi
  if (( ${#dbs[@]} == 0 )); then
    die "No database owned by $db_user was found to back up before the update; refusing to switch without a pg_dump -Fc backup."
  fi
  if [[ -L $BACKUP_DIR ]]; then die "Refusing a symbolic-link backup folder: $BACKUP_DIR"; fi
  if [[ ! -d $BACKUP_DIR ]]; then
    install -d -m 0700 -o root -g root -- "$BACKUP_DIR"
    add_change "Created root-only database backup folder $BACKUP_DIR"
  fi
  if [[ -L $BACKUP_DIR || ! -d $BACKUP_DIR ]]; then die "Database backup folder is not a real folder: $BACKUP_DIR"; fi
  read -r owner group mode < <(stat -c '%u %g %a' -- "$BACKUP_DIR")
  if [[ $owner != 0 || $group != 0 ]] || (( (8#$mode & 0077) != 0 )); then
    die "The database backup folder $BACKUP_DIR must be owned by root and accessible only by root."
  fi
  for db in "${dbs[@]}"; do
    stamp="$(date -u +%Y%m%d%H%M%S).$$.$RANDOM"
    safe=${db//[^A-Za-z0-9_.-]/_}
    out="$BACKUP_DIR/strata-$safe-$stamp.dump"
    BACKUP_TEMP=$out
    errfile=$(mktemp) || die 'Could not create a temporary file for pg_dump errors.'
    PSQL_ERR_FILE=$errfile
    if ( cd /
         export PGCONNECT_TIMEOUT=10 PGSSLMODE="$db_ssl"
         if [[ -n $db_pass ]]; then export PGPASSWORD="$db_pass"; fi
         exec "$pg_dump" -w -Fc --host="$db_host" --port="$db_port" --username="$db_user" --dbname="$db" --file="$out"
       ) 2>"$errfile"; then
      status=0
    else
      status=$?
    fi
    error_text=$(cat "$errfile" 2>/dev/null || true)
    rm -f -- "$errfile"
    PSQL_ERR_FILE=''
    if [[ -n $db_pass ]]; then error_text=${error_text//"$db_pass"/[redacted]}; fi
    if (( status != 0 )) || [[ ! -s $out ]]; then
      rm -f -- "$out" 2>/dev/null || true
      BACKUP_TEMP=''
      die "Could not back up PostgreSQL database $db with pg_dump -Fc: $error_text"
    fi
    if [[ -L $out ]]; then die "Refusing a symbolic-link database backup: $out"; fi
    chown -h root:root -- "$out"
    chmod 0600 -- "$out"
    BACKUP_TEMP=''
    BACKUP_FILES+=("$out")
    add_change "Took PostgreSQL backup of database $db with pg_dump -Fc at $out (root only)"
    printf 'PostgreSQL backup written to %s (root only)\n' "$out" >&2
  done
}

invoke_apply_plan() {
  validate_plan_mount_folders
  TRANSACTION=1
  if (( DO_SERVICE || EXISTING_SERVICE )); then
    ensure_service_account
  fi
  if (( DO_POSTGRES )); then invoke_postgres_step; fi
  if (( DO_REDIS )); then invoke_redis_step; fi
  if (( DO_STRATA )); then copy_release_to_staging; fi
  local key need_state_init=0
  if (( CONFIG_DIRTY )); then
    if (( ! CFG_BUILT )); then
      for key in "${CONFIG_KEYS[@]}"; do NEWCFG[$key]=$(existing_value "$key" ''); done
      if [[ -z ${NEWCFG[data_dir]} ]]; then NEWCFG[data_dir]="$STATE_ROOT/data"; fi
      if [[ -z ${NEWCFG[secrets_dir]} ]]; then NEWCFG[secrets_dir]="$STATE_ROOT/secrets"; fi
    fi
    need_state_init=1
  elif (( EXISTING_CONFIG && (DO_SERVICE || EXISTING_SERVICE) )); then
    # An earlier run may have skipped the service, leaving the config and state folders admin-only.
    NEWCFG[data_dir]=$(existing_value data_dir "$STATE_ROOT/data")
    NEWCFG[files_dir]=$(existing_value files_dir '')
    NEWCFG[secrets_dir]=$(existing_value secrets_dir "$STATE_ROOT/secrets")
    need_state_init=1
  fi
  if (( need_state_init )); then
    validate_safe_state_folder "${NEWCFG[data_dir]}" 'data_dir'
    validate_safe_state_folder "${NEWCFG[files_dir]}" 'files_dir'
    validate_safe_state_folder "${NEWCFG[secrets_dir]}" 'secrets_dir'
    validate_distinct_state_folders
    initialize_state_folders
    if (( CONFIG_DIRTY )); then
      new_prepared_configuration
    else
      protect_config_file "$CONFIG_PATH"
      add_change 'Refreshed folder and configuration access for the service account'
    fi
  fi

  if (( UPDATE && EXISTING_CONFIG && (DO_STRATA || DO_SERVICE) )); then
    backup_databases
  fi
  if (( EXISTING_SERVICE && DO_SERVICE )); then
    stop_strata_service
    add_change "Ensured systemd unit $SERVICE_NAME is stopped for update"
  fi
  if (( DO_STRATA )); then switch_program_files; fi
  if (( CONFIG_DIRTY )); then switch_configuration; fi
  if (( DO_SERVICE )); then register_strata_service; fi
  if (( DO_SERVICE )); then
    invoke_explicit_upgrade
    if (( EXISTING_SERVICE && ! SERVICE_WAS_RUNNING )); then
      add_change "Left systemd unit $SERVICE_NAME stopped, as it was before this run"
    else
      start_strata_service
    fi
  fi
  TRANSACTION=0
  COMMITTED=1
  UNIT_APPLIED=0
  HAD_OLD_UNIT=0
  OLD_UNIT_TEXT=''

  if (( PROGRAM_SWITCH && PROGRAM_HAD_OLD )) && [[ -n $PROGRAM_ROLLBACK && -d $PROGRAM_ROLLBACK ]]; then
    local previous="$PROGRAM_DIR.previous"
    if [[ -d $previous ]]; then
      rm -rf -- "$previous"
      add_change "Removed older retained program copy $previous"
    fi
    mv -- "$PROGRAM_ROLLBACK" "$previous"
    add_change "Kept previous Strata program beside the active one at $previous"
  fi
  PROGRAM_SWITCH=0
  PROGRAM_ROLLBACK=''
  CONFIG_APPLIED=0
  if (( DO_SERVICE )); then
    if (( EXISTING_SERVICE && ! SERVICE_WAS_RUNNING )); then
      :
    else
      add_change "Started/restarted systemd unit $SERVICE_NAME"
    fi
  elif (( CONFIG_DIRTY )); then
    add_change 'Service was not started because step 5 was skipped'
  fi
}

# ------------------------------ main ------------------------------

while (($#)); do
  case "$1" in
    --dry-run) DRY_RUN=1 ;;
    --release-dir)
      if (($# < 2)); then die '--release-dir needs a folder.'; fi
      RELEASE_INPUT=$2
      shift
      ;;
    --release-dir=*) RELEASE_INPUT=${1#*=} ;;
    -h|--help) usage; exit 0 ;;
    *) usage >&2; die "Unknown argument: $1" ;;
  esac
  shift
done

if (( DRY_RUN )); then
  show_dry_run
  exit 0
fi

trap on_error ERR
trap 'finish_failure 130 "interrupted (INT)."' INT
trap 'finish_failure 143 "terminated (TERM)."' TERM
trap 'finish_failure 129 "hangup (HUP)."' HUP
trap cleanup_scratch EXIT

if [[ $(uname -s) != Linux ]]; then die 'This installer supports Linux only.'; fi
if (( EUID != 0 )); then die 'Run this installer as root (for example with sudo).'; fi
if [[ ! -r /etc/os-release ]]; then die 'Cannot read /etc/os-release; this version supports Debian and Ubuntu only.'; fi
# shellcheck disable=SC1091
. /etc/os-release
if [[ ${ID:-} != debian && ${ID:-} != ubuntu ]]; then
  die "This first version supports Debian and Ubuntu with apt/systemd only (found ID=${ID:-unknown}). See installer/README.md for how other distributions differ."
fi
if ! command -v apt-get >/dev/null 2>&1 || ! command -v systemctl >/dev/null 2>&1; then
  die 'This first version needs apt-get and systemd.'
fi
assert_scram_self_check

find_existing_installation
UPDATE=0
if (( EXISTING_CONFIG || EXISTING_PROGRAM || EXISTING_SERVICE )); then UPDATE=1; fi
printf 'Strata installer for Linux (Debian/Ubuntu)\n'
if (( UPDATE )); then
  printf 'Existing installation found. Answers are offered again; existing files are only replaced after confirmation.\n'
else
  printf 'First installation on this computer.\n'
fi
printf '\n'

printf 'Step 1 - PostgreSQL (optional)\n'
default_do=0
if (( ! UPDATE )); then default_do=1; fi
ask_yes_no 'Set up PostgreSQL now (install or provision role/database)?' "$default_do"
DO_POSTGRES=$ANSWER
if (( DO_POSTGRES )); then read_postgres_step; fi

printf '\nStep 2 - Redis (optional)\n'
ask_yes_no 'Set up or change shared Redis settings?' 0
DO_REDIS=$ANSWER
if (( DO_REDIS )); then read_redis_step; fi

printf '\nStep 3 - Strata program\n'
ask_yes_no 'Copy/replace Strata program files now?' 1
DO_STRATA=$ANSWER
if (( DO_STRATA )); then
  source_dir=$RELEASE_INPUT
  if [[ -z $source_dir ]]; then
    if (( UPDATE )); then
      ask_text 'Built release folder (contains strata, apps and client)' "$PROGRAM_DIR" 0 0 0
    else
      ask_text 'Built release folder (contains strata, apps and client)' '' 0 0 0
    fi
    source_dir=$REPLY_VALUE
  fi
  get_release_layout "$source_dir"
fi

printf '\nStep 4 - Configuration\n'
default_review=0
if (( ! UPDATE )); then default_review=1; fi
ask_yes_no 'Review or change configuration answers now?' "$default_review"
DO_CONFIG=$ANSWER
if (( DO_CONFIG )); then
  read_configuration_step
  CONFIG_DIRTY=1
elif (( DO_POSTGRES || DO_REDIS )); then
  if (( ! EXISTING_CONFIG )); then die 'A configuration is needed before these answers can be written. Rerun and choose to review configuration answers.'; fi
  CONFIG_DIRTY=1
fi

if (( UPDATE && DO_STRATA && ! DO_CONFIG )); then
  expected_client="$PROGRAM_DIR/$RELEASE_CLIENT_REL"
  existing_client=$(existing_value client_dir '')
  existing_client=${existing_client%/}
  expected_client=${expected_client%/}
  if [[ -n $existing_client && $existing_client != "$expected_client" ]]; then
    die "The new release's client folder is $expected_client, but the existing configuration names $existing_client. Rerun and choose to review configuration answers."
  fi
fi

runtime_change=0
if (( DO_STRATA || CONFIG_DIRTY )); then runtime_change=1; fi
printf '\nStep 5 - Service\n'
ask_yes_no 'Register and start/restart the Strata service now?' 1
DO_SERVICE=$ANSWER
if (( UPDATE && EXISTING_SERVICE && DO_SERVICE == 0 && (runtime_change || DO_POSTGRES || DO_REDIS) )); then
  printf 'The service must be stopped to apply the answers above, so nothing was changed.\n'
  exit 0
fi
if (( DO_SERVICE )); then
  have_program=0
  have_config=0
  if (( DO_STRATA || EXISTING_PROGRAM )); then have_program=1; fi
  if (( CONFIG_DIRTY || EXISTING_CONFIG )); then have_config=1; fi
  if (( have_program == 0 || have_config == 0 )); then
    die 'The service needs both the Strata program and a configuration. Enable those steps, or skip the service.'
  fi
fi
if (( (runtime_change || DO_POSTGRES || DO_REDIS || DO_SERVICE) == 0 )); then
  printf 'No changes requested.\n'
  exit 0
fi
if (( CONFIG_DIRTY && CHANGE_ADMIN )); then
  if (( ! DO_STRATA )) && [[ ! -x "$PROGRAM_DIR/strata" ]]; then
    die 'Strata executable is needed to seal the master password. Enable the program step (or install a program) and rerun.'
  fi
fi
if (( DO_POSTGRES && PG_INSTALL == 0 )) && ! command -v psql >/dev/null 2>&1; then
  die 'psql is needed to provision an existing PostgreSQL server. Install postgresql-client and rerun.'
fi
if (( UPDATE && EXISTING_CONFIG && (DO_STRATA || DO_SERVICE) )) && ! command -v pg_dump >/dev/null 2>&1; then
  die 'pg_dump is needed to back up the database before an update. Install postgresql-client and rerun.'
fi

UPGRADE_APPS=''
many_databases=0
if (( EXISTING_CONFIG )) && [[ -n $(existing_value dbfilter '') ]]; then many_databases=1; fi
if (( DB_ANSWERED )); then
  if [[ -n $DB_FILTER ]]; then many_databases=1; else many_databases=0; fi
fi
if (( CFG_BUILT )); then
  if [[ -n ${NEWCFG[dbfilter]} ]]; then many_databases=1; else many_databases=0; fi
fi
if (( UPDATE && DO_SERVICE && many_databases == 0 )); then
  ask_text 'Apps whose data files to reload explicitly with --upgrade (comma-separated; blank = normal version migrations only)' '' 1 0 0
  UPGRADE_APPS=$REPLY_VALUE
  if [[ -n $UPGRADE_APPS && ! $UPGRADE_APPS =~ ^[a-z_][a-z0-9_]*(,[a-z_][a-z0-9_]*)*$ ]]; then
    die 'Upgrade app names must be lower-case names separated by commas.'
  fi
fi

show_confirmed_plan
invoke_apply_plan
print_changes
exit 0
