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
let workspace: string;

beforeAll(() => {
  fs.mkdirSync(path.join(root, '.tmp'), { recursive: true });
  workspace = fs.mkdtempSync(path.join(root, '.tmp/scanner-'));
  fs.writeFileSync(path.join(workspace, 'config.json'), '{}');
  for (const { label, source } of examples) fs.writeFileSync(path.join(workspace, `${label}.hs`), source);
});

afterAll(() => {
  builds.clear();
  if (workspace) fs.rmSync(workspace, { recursive: true, force: true });
});

test.concurrent.for(languages.flatMap((name) => [false, true].map((debug) => ({ name, debug }))))(
  'preserves deep $name patterns and following-name ranges in native builds with debug=$debug',
  { timeout: 300_000 },
  async ({ name, debug }, { expect }) => {
    const library = await build(name, debug);
    for (const { label, source } of examples) {
      const input = path.join(workspace, `${label}.hs`);
      const tail = await parseTail(library, name, input);
      const row = source.split('\n').length - 2;
      expect(tail, label).toContain(
        `    (bind [${row}, 0] - [${row}, 13]\n      name: (variable [${row}, 0] - [${row}, 9])`
      );
    }
  }
);

test.concurrent('scanner diagnostics preserve long-line trees', async ({ expect }) => {
  const debug = await build('haskell', true);
  const optimized = await build('haskell', false);
  await run(cli, ['test', '--lib-path', debug, '--lang-name', 'haskell'], options);

  const input = path.join(workspace, 'diagnostics.hs');
  const parse = (library: string): Promise<{ stdout: string; stderr: string }> =>
    run(cli, ['parse', '--lib-path', library, '--lang-name', 'haskell', input], options);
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

function build(name: string, debug: boolean): Promise<string> {
  const library = path.join(workspace, `${name}-${debug ? 'debug' : 'optimized'}.dylib`);
  let pending = builds.get(library);
  if (!pending) {
    const args = ['build', ...(debug ? ['-0'] : []), '-o', library, name === 'hsc' ? 'hsc' : '.'];
    pending = run(cli, args, options).then(() => library);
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
  const child = spawn(cli, args, { cwd: root, timeout: 120_000, stdio: ['ignore', 'pipe', 'pipe'] });
  // On macOS concurrent debug scanners spend more CPU writing to /dev/null than to independent pipes.
  child.stderr.resume();
  let tail = '';
  child.stdout.setEncoding('utf8').on('data', (chunk: string) => {
    tail = (tail + chunk).slice(-4096);
  });
  const [code] = await once(child, 'close');
  if (code !== 0) throw new Error(`Failed to parse ${input} with ${library}\n${tail}`);
  return tail;
}
