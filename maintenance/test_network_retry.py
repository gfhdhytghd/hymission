"""Offline checks for one or more maintenance run.py scripts."""
from contextlib import redirect_stderr
from io import StringIO
from pathlib import Path
import runpy
import subprocess
import sys
from tempfile import TemporaryDirectory
from unittest.mock import call, patch


def verify_retry(script, temp):
    # The plugin script reads its repository config during import.
    with patch.object(Path, 'read_text', return_value='{"owner": "test", "repos": {}}'):
        run_net = runpy.run_path(str(script))['run_net']

    git = ('git', 'fetch', 'origin')
    gh = ('gh', 'api', 'repos/test/project/issues')
    dns = 'fatal: Could not resolve host: github.com\n'
    offline = subprocess.CompletedProcess(git, 128, '', dns)
    delays = [call(60), call(60), call(60), call(600)]

    with patch('subprocess.run', return_value=offline) as run, patch('time.sleep') as sleep:
        with redirect_stderr(StringIO()) as journal:
            try:
                run_net(*git)
            except subprocess.CalledProcessError as error:
                assert error.stderr == dns
                assert error.returncode == 128
            else:
                raise AssertionError('expected the final failure to raise')
        assert run.call_count == 5
        assert sleep.call_args_list == delays
        assert journal.getvalue().splitlines().count(dns.rstrip()) == 5
        assert 'network retry 4/4 in 600s: git fetch origin: ' + dns in journal.getvalue()

    with patch('subprocess.run', side_effect=[
        subprocess.CompletedProcess(gh, 1, 'unexpected EOF', ''),
        subprocess.CompletedProcess(gh, 0, '[]\n', ''),
    ]) as run, patch('time.sleep') as sleep, redirect_stderr(StringIO()):
        assert run_net(*gh).stdout == '[]\n'
        assert run.call_count == 2
        sleep.assert_called_once_with(60)

    for command, output, stderr in [
        (git, '', 'fatal: Authentication failed\n'),
        (git, '', 'error: RPC failed; HTTP 403 curl 22\n'),
        (git, '', ' ! [rejected] TLS -> TLS (non-fast-forward)\n'),
        (git, '', 'fatal: bad option TLS\nusage: git fetch\n'),
        (gh, 'TLS and EOF', 'gh: Not Found (HTTP 404)\n'),
        (gh, 'HTTP 404: TLS endpoint not found', ''),
    ]:
        failure = subprocess.CompletedProcess(command, 1, output, stderr)
        with patch('subprocess.run', return_value=failure) as run, patch('time.sleep') as sleep:
            with redirect_stderr(StringIO()):
                try:
                    run_net(*command)
                except subprocess.CalledProcessError as error:
                    assert error.stderr == stderr
                else:
                    raise AssertionError('expected immediate failure')
            run.assert_called_once()
            sleep.assert_not_called()

    push = ('git', 'push', 'origin', 'main')
    rejection = subprocess.CompletedProcess(push, 1, None, 'non-fast-forward')
    with patch('subprocess.run', side_effect=[offline, rejection]) as run, patch('time.sleep') as sleep:
        with redirect_stderr(StringIO()):
            assert run_net(*push, check=False, stdout=None) is rejection
        assert run.call_count == 2
        sleep.assert_called_once_with(60)

    checkout = temp / 'repo'
    clone = ('git', 'clone', 'https://example.invalid/repo.git', str(checkout))
    attempts = []

    def clone_attempt(args, **kwargs):
        assert args == clone
        checkout.mkdir()  # Fails if anything from a previous attempt remains.
        (checkout / 'partial').touch()
        attempts.append(args)
        if len(attempts) == 1:
            return subprocess.CompletedProcess(args, 128, '', dns)
        return subprocess.CompletedProcess(args, 0, 'cloned', '')

    with patch('subprocess.run', side_effect=clone_attempt), patch('time.sleep') as sleep:
        with redirect_stderr(StringIO()):
            assert run_net(*clone, clone_target=checkout).stdout == 'cloned'
        sleep.assert_called_once_with(60)
    assert checkout.is_dir()


if __name__ == '__main__':
    for filename in sys.argv[1:] or [Path(__file__).with_name('run.py')]:
        script = Path(filename).resolve()
        with TemporaryDirectory() as directory:
            verify_retry(script, Path(directory))
        print(f'PASS: {script}')
