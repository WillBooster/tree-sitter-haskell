import { spawn } from 'node:child_process';
import path from 'node:path';

import { expect, test } from 'vitest';

const repositoryRoot = path.resolve(import.meta.dirname, '../..');

const KillMargin = 10_000;

// Vitest can kill the worker before it forwards Ctrl-C, and the launcher can signal the
// entire process tree. Only the watcher inherits ignored SIGTERM so it survives until
// the pipe closes and can give Git time to release locks before killing stalled parsers.
const RunInGroup = `
set +o monitor
set +o errexit
exec 3<&0
trap "" TERM
(
  read -r -t "$1" <&3
  kill -TERM -- -$$
  sleep 0.5
  kill -KILL -- -$$
) &
watcher=$!
trap - TERM
shift
"$@" </dev/null 3<&-
status=$?
kill -KILL "$watcher"
wait "$watcher" 2>/dev/null
exit "$status"
`;

export function testCommand(name: string, command: [string, ...string[]], timeout: number): void {
  test(
    name,
    async () => {
      // An inherited TMOUT would otherwise shorten the watcher's read.
      const seconds = Math.ceil((timeout + KillMargin) / 1000);
      const child = spawn('bash', ['-c', RunInGroup, 'bash', String(seconds), ...command], {
        cwd: repositoryRoot,
        detached: true,
        // The CLI caches compiled parsers by language name in a directory shared by every checkout and reuses one that is
        // newer than the sources, so another checkout's parser could be tested instead of this one, also through a
        // TREE_SITTER_LIBDIR set in the environment.
        env: { ...process.env, TREE_SITTER_LIBDIR: `${repositoryRoot}/.tmp/tree-sitter-lib` },
      });
      let output = '';
      child.stdout.on('data', (data) => (output += data));
      child.stderr.on('data', (data) => (output += data));
      let timedOut = false;
      const timer = setTimeout(() => {
        timedOut = true;
        child.stdin.end();
      }, timeout);
      const exitCode = await new Promise((resolve) => child.on('close', resolve));
      clearTimeout(timer);
      expect(timedOut, output).toBe(false);
      expect(exitCode, output).toBe(0);
    },
    timeout + KillMargin
  );
}
