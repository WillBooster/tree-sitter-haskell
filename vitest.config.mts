import { playwright } from '@vitest/browser-playwright';
import { defineConfig } from 'vitest/config';
import { BaseSequencer, type TestSpecification } from 'vitest/node';

const BrowserTests = ['test/e2e/browser.test.ts'];

class ExamplesFirst extends BaseSequencer {
  override async sort(files: TestSpecification[]): Promise<TestSpecification[]> {
    // oxlint-disable-next-line unicorn/no-array-sort -- This calls Vitest's sequencer, which returns a new array.
    const ordered = await super.sort(files);
    // Without cached durations Vitest runs small files last, delaying the pinned repository downloads.
    const index = ordered.findIndex(
      (file) =>
        file.moduleId.endsWith('/test/unit/examples.test.ts') && !this.ctx.cache.getTestSpecificationResult(file)
    );
    if (index > 0) ordered.unshift(...ordered.splice(index, 1));
    return ordered;
  }
}

export default defineConfig({
  test: {
    // tsconfig.json declares the `vitest/globals` types, so the runner must provide those globals.
    globals: true,
    projects: [
      {
        plugins: [
          {
            name: 'examples-first',
            configureVitest({ project, vitest }) {
              const { sequence } = vitest.config;
              if (project.config.maxWorkers > 1 && sequence.sequencer === BaseSequencer) {
                sequence.sequencer = ExamplesFirst;
              }
            },
          },
        ],
        test: {
          name: 'node',
          globalSetup: 'test/helpers/installCli.ts',
          include: ['test/{unit,e2e}/**/*.test.ts'],
          exclude: BrowserTests,
        },
      },
      {
        test: {
          name: 'browser',
          include: BrowserTests,
          browser: {
            enabled: true,
            headless: true,
            provider: playwright(),
            instances: [{ browser: 'chromium' }],
          },
        },
      },
    ],
  },
});
