import { idText, nameText, weightText } from "./input-values";

export type NodeBase = {
  id: number;
  flow?: number;
};

type StateNodeBase = {
  stateId: number;
  layerId?: number;
};

export type CluNode<T extends string = "moduleId"> = {
  [key in T]: number;
} & NodeBase;

export type CluStateNode = CluNode & StateNodeBase;

export type Clu = CluNode[];

export type MetaClu = CluNode<"meta">[];

export type TreeNode = {
  path: number[];
  modules?: number[];
  mec?: number;
  name?: string;
} & NodeBase;

export type TreeStateNode = TreeNode & StateNodeBase;

export type Tree = TreeNode[];

export type StateTree = TreeStateNode[];

export type FileTypes = Clu | MetaClu | Tree | StateTree;

const isClu = (file: FileTypes): file is Clu | MetaClu => {
  const clu = file as Clu | MetaClu;
  return clu.length > 0 && ("moduleId" in file[0] || "meta" in file[0]);
};

const isTree = (file: FileTypes): file is Tree | StateTree => {
  const clu = file as Tree | StateTree;
  return clu.length > 0 && "path" in file[0];
};

export default function fileToString(file: FileTypes): string {
  if (file.length === 0) {
    return "";
  }

  if (isClu(file)) {
    return cluToString(file);
  } else if (isTree(file)) {
    return treeToString(file);
  }

  throw new TypeError(
    "A file must be a string or an array of rows with moduleId, meta or path",
  );
}

function cluToString(clu: Clu | MetaClu): string {
  const isMeta = !("moduleId" in clu[0]);
  let result = "";

  for (const [i, row] of clu.entries()) {
    const node = row as Partial<CluStateNode & CluNode<"meta">>;
    const at = `clu row ${i}:`;
    if (isMeta) {
      // A meta file has no flow column: one would be read as more metadata.
      result += `${idText(node.id, `${at} id`)} ${idText(node.meta, `${at} meta`)}\n`;
      continue;
    }
    const id = idText(node.id, `${at} id`);
    const moduleId = idText(node.moduleId, `${at} moduleId`);
    const flow =
      node.flow != null ? weightText(node.flow, `${at} flow`) : undefined;
    if (node.stateId != null) {
      // The first column of a state network's clu is the state id, and the
      // physical node and its layer follow the flow.
      result += `${idText(node.stateId, `${at} stateId`)} ${moduleId} ${flow ?? 0} ${id}`;
      if (node.layerId != null) {
        result += ` ${idText(node.layerId, `${at} layerId`)}`;
      }
    } else {
      if (node.layerId != null) {
        throw new TypeError(`${at} give stateId with layerId`);
      }
      result += `${id} ${moduleId}`;
      if (flow != null) result += ` ${flow}`;
    }
    result += "\n";
  }

  return result;
}

function treeToString(tree: Tree | StateTree): string {
  let result = "";

  for (const [i, row] of tree.entries()) {
    const node = row as TreeNode & Partial<StateNodeBase>;
    const at = `tree row ${i}:`;
    if (!Array.isArray(node.path) || node.path.length === 0) {
      throw new TypeError(`${at} path must be an array of integers`);
    }
    const path = Array.from(node.path, (step) => idText(step, `${at} path`));
    const flow = weightText(node.flow ?? 0, `${at} flow`);
    const id = idText(node.id, `${at} id`);
    const name = nameText(node.name ?? id, `${at} name`);

    result += `${path.join(":")} ${flow} ${name}`;
    if (node.stateId != null) {
      result += ` ${idText(node.stateId, `${at} stateId`)}`;
    }
    result += ` ${id}`;
    if (node.layerId != null) {
      // Without the state id, the reader would take the node for the state and
      // the layer for the node.
      if (node.stateId == null) {
        throw new TypeError(`${at} give stateId with layerId`);
      }
      result += ` ${idText(node.layerId, `${at} layerId`)}`;
    }
    result += "\n";
  }

  return result;
}
