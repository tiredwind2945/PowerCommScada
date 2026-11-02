#!/usr/bin/env python3
"""Prepare the fixed local MySQL target for a new installed deployment only.

No recovery or upgrade is attempted. A private journal permanently blocks retries;
any interrupted or failed run must be inspected by an operator.
"""
import json
import contextlib
import pwd
import select
import time
import os
import re
from pathlib import Path
import secrets
import stat
import subprocess
import tempfile

TEMPLATE = ("# Provision the database/schema and administrator explicitly before startup.\n"
            "# POWERCOMMSCADA_MYSQL_PASSWORD='...'\n"
            "# POWERCOMMSCADA_IDENTITY_PEPPER_V1='...'\n"
            "# Optional: configure a custom administrator bootstrap password via SecretRef.\n")


class PreparationError(RuntimeError):
    pass


def _private_create(path, content):
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
    with os.fdopen(fd, 'w', encoding='utf-8') as stream:
        stream.write(content)
        stream.flush()
        os.fsync(stream.fileno())


def _record(path, stage):
    # Open the original private journal without following a replacement symlink.
    fd = os.open(path, os.O_WRONLY | os.O_APPEND | os.O_NOFOLLOW)
    try:
        info = os.fstat(fd)
        if (not stat.S_ISREG(info.st_mode) or info.st_uid != os.geteuid()
                or stat.S_IMODE(info.st_mode) != 0o600 or info.st_nlink != 1):
            raise PreparationError('unsafe preparation journal')
        with os.fdopen(fd, 'w', encoding='utf-8', closefd=False) as stream:
            stream.write(json.dumps({'stage': stage}, ensure_ascii=True) + '\n')
            stream.flush()
            os.fsync(stream.fileno())
    finally:
        os.close(fd)


def _install_secrets(path, password, pepper, expected_uid):
    if type(expected_uid) is not int or expected_uid < 0:
        raise PreparationError('expected secrets owner must be specified')
    _checked_path(path, owners={0, os.geteuid(), expected_uid}, private=True)
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW)
    try:
        original = os.fstat(fd)
        if (not stat.S_ISREG(original.st_mode) or stat.S_IMODE(original.st_mode) != 0o600
                or original.st_uid != expected_uid or original.st_nlink != 1):
            raise PreparationError('secrets template is not a private regular file')
        with os.fdopen(os.dup(fd), 'r', encoding='utf-8') as stream:
            if stream.read() != TEMPLATE:
                raise PreparationError('secrets file is not the original unmodified template')
        tmp_fd, tmp_name = tempfile.mkstemp(prefix='.new-secrets-', dir=path.parent)
        try:
            os.fchmod(tmp_fd, stat.S_IMODE(original.st_mode))
            if os.geteuid() == 0:
                os.fchown(tmp_fd, original.st_uid, original.st_gid)
            with os.fdopen(tmp_fd, 'w', encoding='utf-8') as stream:
                stream.write("POWERCOMMSCADA_MYSQL_PASSWORD='" + password + "'\n")
                stream.write("POWERCOMMSCADA_IDENTITY_PEPPER_V1='" + pepper + "'\n")
                stream.flush()
                os.fsync(stream.fileno())
            current = path.lstat()
            if (current.st_dev, current.st_ino, current.st_mtime_ns, current.st_size) != (original.st_dev, original.st_ino, original.st_mtime_ns, original.st_size):
                raise PreparationError('secrets template changed during preparation')
            os.replace(tmp_name, path)
            directory = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
            try:
                os.fsync(directory)
            finally:
                os.close(directory)
        finally:
            if os.path.exists(tmp_name):
                os.unlink(tmp_name)
    finally:
        os.close(fd)


def _checked_path(path, *, owners=None, private=False, require_socket=False):
    path = Path(path)
    if not path.is_absolute() or '..' in path.parts:
        raise PreparationError('path must be absolute and must not contain ..')
    parent = Path('/')
    try:
        for part in path.parts[1:-1]:
            parent /= part
            st = parent.lstat()
            if stat.S_ISLNK(st.st_mode) or not stat.S_ISDIR(st.st_mode):
                raise PreparationError('path contains a symbolic link or non-directory')
            # root-owned sticky shared directories such as /tmp are allowed.
            if owners is not None and st.st_uid not in owners:
                raise PreparationError('path contains an ancestor with an untrusted owner')
            if st.st_mode & 0o022 and not (st.st_uid == 0 and st.st_mode & stat.S_ISVTX):
                raise PreparationError('path contains a writable ancestor directory')
        st = path.lstat()
        if stat.S_ISLNK(st.st_mode):
            raise PreparationError('symbolic links are not accepted')
        if require_socket and not stat.S_ISSOCK(st.st_mode):
            raise PreparationError('a local MySQL socket is required')
        if private and (not stat.S_ISREG(st.st_mode) or stat.S_IMODE(st.st_mode) & 0o077 or st.st_nlink != 1):
            raise PreparationError('MySQL defaults file must be private')
        if owners is not None and st.st_uid not in owners:
            raise PreparationError('path has an untrusted owner')
    except OSError as exc:
        raise PreparationError('cannot safely inspect MySQL path') from exc
    return path


def _open_defaults(path):
    path = _checked_path(path, owners={0, os.geteuid()}, private=True)
    try:
        fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW)
        st = os.fstat(fd)
        if (not stat.S_ISREG(st.st_mode) or st.st_uid not in {0, os.geteuid()}
                or stat.S_IMODE(st.st_mode) & 0o077 or st.st_nlink != 1 or st.st_size > 16384):
            raise PreparationError('unsafe MySQL defaults file')
        data = os.read(fd, 16385)
        if len(data) > 16384:
            raise PreparationError('MySQL defaults file too large')
        # Only credentials are allowed; other mysql options can execute SQL,
        # alter authentication or redirect connections. Do not print contents.
        lines = data.decode('utf-8').splitlines()
        section = False
        seen = set()
        for raw in lines:
            line = raw.strip()
            if not line or line.startswith(('#', ';')):
                continue
            if line == '[client]' and not section:
                section = True
                continue
            match = re.fullmatch(r'(user|password)\s*=\s*([^\r\n]*)', line)
            if not section or not match or match.group(1) in seen:
                raise PreparationError('MySQL defaults file may contain only client user and password')
            seen.add(match.group(1))
        if not section or 'user' not in seen:
            raise PreparationError('MySQL defaults file needs a client user')
        os.lseek(fd, 0, os.SEEK_SET)
        return fd
    except (OSError, UnicodeError) as exc:
        if 'fd' in locals(): os.close(fd)
        raise PreparationError('cannot safely read MySQL defaults file') from exc
    except Exception:
        if 'fd' in locals(): os.close(fd)
        raise


class _MysqlSession:
    """One socket connection. Any missing sentinel makes the outcome unknown."""
    def __init__(self, command, *, pass_fds=(), timeout=30, env=None):
        self.command, self.pass_fds, self.timeout, self.env = command, pass_fds, timeout, env
        self.process = None
        self.buffer = b''

    def __enter__(self):
        try:
            self.process = subprocess.Popen(self.command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                            stderr=subprocess.DEVNULL, bufsize=0, pass_fds=self.pass_fds, env=self.env)
        except OSError as exc:
            raise PreparationError('cannot start MySQL session') from exc
        return self

    def __call__(self, statement):
        if not self.process or self.process.poll() is not None:
            raise PreparationError('MySQL session ended; operation result may be unknown')
        marker = 'POWERCOMM_END_' + secrets.token_hex(16)
        rows = []
        try:
            # --unbuffered forces mysql to flush every row while stdout is a pipe.
            self.process.stdin.write((statement + "\nSELECT '" + marker + "';\n").encode('utf-8'))
            deadline = time.monotonic() + self.timeout
            while True:
                end = self.buffer.find(b'\n')
                if end >= 0:
                    line, self.buffer = self.buffer[:end].rstrip(b'\r'), self.buffer[end + 1:]
                    if line == marker.encode('ascii'):
                        return b'\n'.join(rows).decode('utf-8').strip()
                    rows.append(line)
                    if sum(map(len, rows)) > 1024 * 1024:
                        raise PreparationError('MySQL response exceeds limit; result unknown')
                    continue
                if len(self.buffer) > 1024 * 1024:
                    raise PreparationError('MySQL response exceeds limit; result unknown')
                remaining = deadline - time.monotonic()
                if remaining <= 0 or not select.select([self.process.stdout], [], [], remaining)[0]:
                    raise PreparationError('MySQL operation timed out; result unknown')
                chunk = os.read(self.process.stdout.fileno(), 65536)
                if not chunk:
                    raise PreparationError('MySQL session ended; result unknown')
                self.buffer += chunk
        except (OSError, UnicodeError) as exc:
            raise PreparationError('MySQL operation failed; result unknown') from exc

    def __exit__(self, *args):
        if self.process:
            self.process.terminate()
            try:
                self.process.wait(timeout=2)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
            for stream in (self.process.stdin, self.process.stdout):
                if stream: stream.close()


@contextlib.contextmanager
def _mysql_session(*, mysql_socket, mysql_port=3306, mysql_command='mysql', defaults_file=None):
    if type(mysql_port) is not int or not 1 <= mysql_port <= 65535:
        raise PreparationError('invalid local MySQL port')
    owners = {0, os.geteuid()}
    try: owners.add(pwd.getpwnam('mysql').pw_uid)
    except KeyError: pass
    mysql_socket = _checked_path(mysql_socket, owners=owners, require_socket=True)
    defaults_fd = _open_defaults(defaults_file) if defaults_file else None
    command = [str(mysql_command)]
    if defaults_fd is not None:
        command.append('--defaults-file=/proc/self/fd/' + str(defaults_fd))
    else:
        command.append('--no-defaults')
    command += ['--protocol=SOCKET', '--socket=' + str(mysql_socket),
                '--batch', '--skip-column-names', '--unbuffered', '--skip-reconnect']
    try:
        # mysql --no-defaults still reads .mylogin.cnf: use a fresh private HOME
        # and a minimal environment, and do not inherit MYSQL_* overrides.
        with tempfile.TemporaryDirectory(prefix='powercomm-mysql-home-') as home:
            env = {'HOME': home, 'PATH': '/usr/sbin:/usr/bin:/sbin:/bin', 'LC_ALL': 'C'}
            with _MysqlSession(command, pass_fds=(defaults_fd,) if defaults_fd is not None else (), env=env) as session:
                yield session
    finally:
        if defaults_fd is not None: os.close(defaults_fd)


def _inspect_session(sql, mysql_port):
    grants = sql('SHOW GRANTS FOR CURRENT_USER;').splitlines()
    # MySQL 8 commonly expands ALL PRIVILEGES into individual static names.
    # A direct global grant with grant option must cover every privilege that
    # GRANT ALL ON the new schema may delegate, plus create-user and visibility.
    required = {'SELECT', 'INSERT', 'UPDATE', 'DELETE', 'CREATE', 'DROP',
                'REFERENCES', 'INDEX', 'ALTER', 'SHOW DATABASES',
                'CREATE TEMPORARY TABLES', 'LOCK TABLES', 'EXECUTE',
                'CREATE VIEW', 'SHOW VIEW', 'CREATE ROUTINE', 'ALTER ROUTINE',
                'CREATE USER', 'EVENT', 'TRIGGER'}
    authorized = False
    for line in grants:
        match = re.fullmatch(r'GRANT (.+) ON \*\.\* TO .+ WITH GRANT OPTION', line.upper())
        if match:
            privileges = {part.strip() for part in match.group(1).split(',')}
            if 'ALL PRIVILEGES' in privileges or required.issubset(privileges):
                authorized = True
                break
    if not authorized:
        raise PreparationError('local MySQL account lacks directly verifiable global administrator privileges')
    observed = sql("SELECT @@port, (SELECT COUNT(*) FROM information_schema.schemata WHERE schema_name='powercommscada'), (SELECT COUNT(*) FROM mysql.user WHERE User='powercommscada_app');")
    if observed != f'{mysql_port}\t0\t0':
        raise PreparationError('socket port mismatch, fixed database/account exists, or checks are inconclusive')
    server_uuid = sql('SELECT @@server_uuid;')
    if not re.fullmatch(r'[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}', server_uuid):
        raise PreparationError('cannot establish local MySQL server identity')
    return {'port': mysql_port, 'serverUuid': server_uuid, 'databaseAbsent': True, 'accountAbsent': True}


def inspect_mysql(*, mysql_socket, mysql_port=3306, mysql_command='mysql', defaults_file=None):
    """Read-only snapshot; preparation independently checks on its own session."""
    with _mysql_session(mysql_socket=mysql_socket, mysql_port=mysql_port,
                        mysql_command=mysql_command, defaults_file=defaults_file) as sql:
        return _inspect_session(sql, mysql_port)


def prepare(*, secrets_file, journal_file, release_dir, mysql_socket, mysql_port=3306,
            mysql_command='mysql', defaults_file=None, expected_secrets_uid, authorized=False):
    """Prepare only an authorized fresh local target; never retry a prior attempt."""
    if not authorized:
        raise PreparationError('explicit authorization for a new empty database is required')
    secrets_file, journal_file, release_dir = map(Path, (secrets_file, journal_file, release_dir))
    with _mysql_session(mysql_socket=mysql_socket, mysql_port=mysql_port,
                        mysql_command=mysql_command, defaults_file=defaults_file) as sql:
        return _prepare_session(sql, secrets_file, journal_file, release_dir,
                                mysql_port, mysql_command, expected_secrets_uid)


def _prepare_session(sql, secrets_file, journal_file, release_dir, mysql_port, mysql_command, expected_secrets_uid):
    evidence = _inspect_session(sql, mysql_port)
    server_uuid = evidence['serverUuid']
    if not (release_dir / 'bin/powercommscada-migrate-mysql').is_file():
        raise PreparationError('installed migration tool is missing')
    try:
        _private_create(journal_file, json.dumps({'stage': 'fresh-target-verified', 'port': mysql_port}) + '\n')
    except FileExistsError as exc:
        raise PreparationError('journal already exists; inspect prior attempt, do not retry automatically') from exc
    password, pepper = secrets.token_hex(32), secrets.token_hex(32)
    _record(journal_file, 'persist-secrets-attempt')
    _install_secrets(secrets_file, password, pepper, expected_secrets_uid)
    _record(journal_file, 'secrets-persisted')
    # Recheck after the journal and secrets are in place; CREATE statements do not
    # use IF NOT EXISTS and must never adopt another actor's database or account.
    if sql("SELECT (SELECT COUNT(*) FROM information_schema.schemata WHERE schema_name='powercommscada'), (SELECT COUNT(*) FROM mysql.user WHERE User='powercommscada_app');") != '0\t0':
        raise PreparationError('database or account appeared; inspect the journal')
    _record(journal_file, 'create-database-attempt')
    sql('CREATE DATABASE powercommscada CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs;')
    _record(journal_file, 'create-user-attempt')
    sql("CREATE USER 'powercommscada_app'@'127.0.0.1' IDENTIFIED BY '" + password + "';")
    _record(journal_file, 'grant-attempt')
    sql("GRANT ALL ON powercommscada.* TO 'powercommscada_app'@'127.0.0.1';")
    if sql("SELECT (SELECT COUNT(*) FROM information_schema.tables WHERE table_schema='powercommscada'), (SELECT COUNT(*) FROM information_schema.routines WHERE routine_schema='powercommscada'), (SELECT COUNT(*) FROM information_schema.events WHERE event_schema='powercommscada');") != '0\t0\t0':
        raise PreparationError('new database is not demonstrably empty; do not migrate')
    _record(journal_file, 'new-database-confirmed-empty')
    # Migration always uses TCP 127.0.0.1. Verify that it reaches the same server
    # as the administrative socket, including when skip-networking is configured.
    tcp_home = tempfile.TemporaryDirectory(prefix='powercomm-mysql-tcp-')
    tcp_fd, tcp_file = tempfile.mkstemp(prefix='client-', dir=tcp_home.name)
    try:
        with os.fdopen(tcp_fd, 'w', encoding='utf-8') as stream:
            stream.write('[client]\nuser=powercommscada_app\npassword=' + password + '\n')
            stream.flush()
            os.fsync(stream.fileno())
        tcp_command = [str(mysql_command), '--defaults-file=' + tcp_file,
                       '--protocol=TCP', '--host=127.0.0.1', '--port=' + str(mysql_port),
                       '--batch', '--skip-column-names']
        try:
            check = subprocess.run(tcp_command, input='SELECT @@server_uuid;\n', text=True,
                                   stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                   env={'HOME': tcp_home.name, 'PATH': '/usr/sbin:/usr/bin:/sbin:/bin', 'LC_ALL': 'C'},
                                   timeout=30, check=False)
        except (OSError, subprocess.TimeoutExpired) as exc:
            raise PreparationError('cannot verify TCP MySQL server identity') from exc
        if check.returncode or check.stdout.strip().lower() != server_uuid.lower():
            raise PreparationError('TCP endpoint differs from the prepared MySQL server')
    finally:
        os.unlink(tcp_file)
        tcp_home.cleanup()
    _record(journal_file, 'tcp-server-identity-verified')
    env = {'PATH': '/usr/sbin:/usr/bin:/sbin:/bin', 'LC_ALL': 'C',
           'POWERCOMMSCADA_MYSQL_PASSWORD': password,
           'LD_LIBRARY_PATH': str(release_dir / 'lib'), 'QT_PLUGIN_PATH': str(release_dir / 'plugins')}
    _record(journal_file, 'migration-attempt')
    try:
        result = subprocess.run([str(release_dir / 'bin/powercommscada-migrate-mysql'), '--port', str(mysql_port),
                                 '--backup-confirmed'], env=env, stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL, timeout=180, check=False)
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise PreparationError('migration failed or result is unknown; inspect original database and journal') from exc
    if result.returncode:
        raise PreparationError('migration failed or result is unknown; inspect original database and journal')
    _record(journal_file, 'migration-complete')
    return {'database': 'powercommscada', 'account': 'powercommscada_app@127.0.0.1',
            'port': mysql_port, 'journal': str(journal_file), 'stage': 'migration-complete'}
