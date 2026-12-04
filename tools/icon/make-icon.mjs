// The app's icon, from brand/mark.svg, drawn with resvg (no browser):
// - src/Kabelpost/Assets/Kabelpost.ico, the executable's icon, at every size
//   Windows asks an exe for
// - site/static/favicon.svg, the mark itself
// Then tools/store-images.ps1 draws the Store logos from the .ico.
//
//   cd tools/icon; npm install; node make-icon.mjs
//
// Run again whenever the mark changes; the outputs are committed.
import { promises as fs } from "node:fs";
import { createRequire } from "node:module";
import path from "node:path";
import { fileURLToPath } from "node:url";

import { Resvg, initWasm } from "@resvg/resvg-wasm";

const here = path.dirname(fileURLToPath(import.meta.url));
const root = path.join(here, "..", "..");
const require = createRequire(import.meta.url);

await initWasm(await fs.readFile(require.resolve("@resvg/resvg-wasm/index_bg.wasm")));
const mark = await fs.readFile(path.join(root, "brand", "mark.svg"), "utf8");

function png(size) {
  const r = new Resvg(mark, { fitTo: { mode: "width", value: size } });
  const out = Buffer.from(r.render().asPng());
  r.free();
  return out;
}

/** An .ico of PNG images (Windows Vista and later read them). */
function ico(images) {
  const header = Buffer.alloc(6 + 16 * images.length);
  header.writeUInt16LE(0, 0);
  header.writeUInt16LE(1, 2);
  header.writeUInt16LE(images.length, 4);
  let offset = header.length;
  images.forEach(({ size, data }, i) => {
    const e = 6 + 16 * i;
    header.writeUInt8(size >= 256 ? 0 : size, e);
    header.writeUInt8(size >= 256 ? 0 : size, e + 1);
    header.writeUInt16LE(1, e + 4); // colour planes
    header.writeUInt16LE(32, e + 6); // bits per pixel
    header.writeUInt32LE(data.length, e + 8);
    header.writeUInt32LE(offset, e + 12);
    offset += data.length;
  });
  return Buffer.concat([header, ...images.map((i) => i.data)]);
}

const sizes = [16, 20, 24, 32, 40, 48, 64, 256];
const target = path.join(root, "src", "Kabelpost", "Assets", "Kabelpost.ico");
await fs.writeFile(target, ico(sizes.map((size) => ({ size, data: png(size) }))));
console.log("wrote", target);

const favicon = path.join(root, "site", "static", "favicon.svg");
await fs.writeFile(favicon, mark);
console.log("wrote", favicon);
