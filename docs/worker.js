// Runs the compiled C++ code off the main thread, so the page stays responsive.
const ready = (async () => {
  const bytes = await (await fetch('atlas.wasm')).arrayBuffer();
  const module = await WebAssembly.compile(bytes);
  const imports = {};
  for (const { module: m, name } of WebAssembly.Module.imports(module)) (imports[m] ??= {})[name] = () => 0;
  const { exports } = await WebAssembly.instantiate(module, imports);
  exports._initialize();
  return exports;
})();

const RUNS = 5;
const median = (t) => t.sort((a, b) => a - b)[t.length >> 1];

onmessage = async ({ data }) => {
  try {
    const atlas = await ready;
    const { type, input, n, seed } = data;
    atlas.generate(input, n, seed);

    if (type === 'sample') {
      const keys = Array.from({ length: data.rows }, (_, i) => BigInt.asUintN(64, atlas.key(i)));
      atlas.reset();
      atlas.run(2);
      postMessage({ type, input, keys, min: BigInt.asUintN(64, atlas.min_key()), range: atlas.range_bits(), digit: atlas.digit_bits(), passes: atlas.passes_run() });
      return;
    }

    const times = [[], [], []];
    for (let r = 0; r < RUNS; r++) {
      for (let alg = 0; alg < 3; alg++) {
        atlas.reset();
        const start = performance.now();
        atlas.run(alg);
        times[alg].push(performance.now() - start);
        if (!atlas.is_sorted()) throw new Error('output is not sorted');
      }
      postMessage({ type: 'progress', done: r + 1, total: RUNS });
    }
    postMessage({ type, input, n, ms: times.map(median) });
  } catch (error) {
    postMessage({ type: 'error', message: String(error.message || error) });
  }
};
