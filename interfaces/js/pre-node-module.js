// The caller owns `compiledEngine`, one object for all its runs. The first run
// compiles the WebAssembly into it, and the runs after only make an instance.
Module["instantiateWasm"] = (imports, receiveInstance) => {
  const engine = Module["compiledEngine"] ?? {};
  engine.module ??= WebAssembly.compile(findWasmBinary());
  engine.module
    .then(async (module) =>
      receiveInstance(await WebAssembly.instantiate(module, imports), module),
    )
    .catch(abort);
};
