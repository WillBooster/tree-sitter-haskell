import { execFile, spawn } from 'node:child_process';
import { once } from 'node:events';
import fs from 'node:fs';
import path from 'node:path';
import { promisify } from 'node:util';

import { afterAll, beforeAll, test } from 'vitest';

import { examples, languages, layoutSource } from '../helpers/scannerExamples.js';

const root = path.resolve(import.meta.dirname, '../..');
const cli = 'script/tree-sitter';
const run = promisify(execFile);
const options = { cwd: root, timeout: 120_000, maxBuffer: 16 * 1024 * 1024 };
const builds = new Map<string, Promise<string>>();
const commands = new Set<Promise<unknown>>();
let workspace: string;

beforeAll(() => {
  fs.mkdirSync(path.join(root, '.tmp'), { recursive: true });
  workspace = fs.mkdtempSync(path.join(root, '.tmp/scanner-'));
  fs.writeFileSync(path.join(workspace, 'config.json'), '{}');
  for (const { label, source } of examples) fs.writeFileSync(path.join(workspace, `${label}.hs`), source);
});

afterAll(async () => {
  // Vitest can finish an aborted test while its native command is still using the workspace.
  await Promise.allSettled(commands);
  builds.clear();
  if (workspace) fs.rmSync(workspace, { recursive: true, force: true });
}, options.timeout + 10_000);

test.concurrent.for(languages.flatMap((name) => [false, true].map((debug) => ({ name, debug }))))(
  'preserves deep $name patterns and following-name ranges in native builds with debug=$debug',
  { timeout: 300_000 },
  async ({ name, debug }, { expect, signal }) => {
    const library = await command(signal, () => build(name, debug));
    for (const { label, source } of examples) {
      const input = path.join(workspace, `${label}.hs`);
      const tail = await command(signal, () => parseTail(library, name, input));
      const row = source.split('\n').length - 2;
      expect(tail, label).toContain(
        `    (bind [${row}, 0] - [${row}, 13]\n      name: (variable [${row}, 0] - [${row}, 9])`
      );
    }
  }
);

test.concurrent('scanner diagnostics preserve long-line trees', async ({ expect, signal }) => {
  const debug = await command(signal, () => build('haskell', true));
  const optimized = await command(signal, () => build('haskell', false));
  await command(signal, () => run(cli, ['test', '--lib-path', debug, '--lang-name', 'haskell'], options));

  const input = path.join(workspace, 'diagnostics.hs');
  const parse = (library: string): Promise<{ stdout: string; stderr: string }> =>
    command(signal, () => run(cli, ['parse', '--lib-path', library, '--lang-name', 'haskell', input], options));
  const check = async (source: string): Promise<string> => {
    fs.writeFileSync(input, source);
    const { stdout, stderr } = await parse(debug);
    const expected = await parse(optimized);
    expect(stdout).toBe(expected.stdout);
    const snapshots = stderr
      .split('\n')
      .filter((line) => line.startsWith('  contexts = ') || line.startsWith('lookahead from '));
    expect(snapshots.length).toBeGreaterThan(0);
    for (const snapshot of snapshots) expect(snapshot.length).toBeLessThan(512);
    return stderr;
  };
  for (const length of [64, 256, 512, 2048]) {
    const text = 'x'.repeat(length);
    const log = await check(`value = "${text}"\nfollowing = 1\n`);
    expect(log).toContain('contexts =');
    expect(log).toContain('result:');
    expect(await check(`-- ${text}\nfollowing = 1\n`)).toContain('characters omitted');
  }
  await check(layoutSource(160, '1'));
}, 300_000);

async function command<T>(signal: AbortSignal, start: () => Promise<T>): Promise<T> {
  signal.throwIfAborted();
  const pending = start();
  commands.add(pending);
  try {
    const result = await pending;
    signal.throwIfAborted();
    return result;
  } finally {
    commands.delete(pending);
  }
}

function build(name: string, debug: boolean): Promise<string> {
  const library = path.join(workspace, `${name}-${debug ? 'debug' : 'optimized'}.dylib`);
  let pending = builds.get(library);
  if (!pending) {
    const args = ['build', ...(debug ? ['-0'] : []), '-o', library, name === 'hsc' ? 'hsc' : '.'];
    pending = run(cli, args, options).then(
      () => library,
      (error: Error) => {
        builds.delete(library);
        throw error;
      }
    );
    builds.set(library, pending);
  }
  return pending;
}

async function parseTail(library: string, name: string, input: string): Promise<string> {
  const args = [
    'parse',
    '--config-path',
    path.join(workspace, 'config.json'),
    '--lib-path',
    library,
    '--lang-name',
    name,
    input,
  ];
  // Concurrent debug scanners contend on /dev/null on macOS, while piping the same logs slows down Linux.
  const child = spawn(cli, args, {
    cwd: root,
    timeout: options.timeout,
    stdio: ['ignore', 'pipe', process.platform === 'darwin' ? 'pipe' : 'ignore'],
  });
  child.stderr?.resume();
  let tail = '';
  child.stdout!.setEncoding('utf8').on('data', (chunk: string) => {
    tail = (tail + chunk).slice(-4096);
  });
  const [code] = await once(child, 'close');
  if (code !== 0) throw new Error(`Failed to parse ${input} with ${library}\n${tail}`);
  return tail;
}
