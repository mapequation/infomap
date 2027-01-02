// Runs one job, as prepared by src/job.ts, and posts what it gives.

let job;

// The filesystem turns a string into an array of numbers, one per byte, before it
// stores it: many times the memory of the network. Encoded text it stores as it is.
function writeFiles() {
  const encoder = new TextEncoder();
  for (const [path, text] of Object.entries(job.files)) {
    FS.mkdirTree(path.slice(0, path.lastIndexOf("/") + 1));
    FS.writeFile(path, encoder.encode(text), { canOwn: true });
  }
  // The engine has its own copy of the texts, so they need not last the whole run.
  delete job.files;
}

function readOutputs() {
  const result = {};
  for (const { key, path, json } of job.outputs) {
    if (!FS.analyzePath(path).exists) continue;
    const content = FS.readFile(path, { encoding: "utf8" });
    result[key] = json ? JSON.parse(content) : content;
  }
  return result;
}

function postError(error) {
  postMessage({ type: "error", content: String(error?.message ?? error) });
}

const received = new Promise((resolve) => {
  onmessage = ({ data }) => resolve(data);
});

var Module = {
  arguments: [],
  preRun() {
    addRunDependency("job");
    received
      .then((data) => {
        job = data;
        Module.arguments.push(...job.argv);
        writeFiles();
        removeRunDependency("job");
      })
      .catch(postError);
  },
  print(content) {
    postMessage({ type: "data", content });
  },
  printErr(content) {
    postMessage({ type: "error", content });
  },
  postRun() {
    const content = readOutputs();
    if (job.missingOutput && Object.keys(content).length === 0) {
      postError(job.missingOutput);
    } else {
      postMessage({ type: "finished", content });
    }
  },
};
