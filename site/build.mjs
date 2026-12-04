// Builds dist/ from content/<lang>/*.html and static/. No dependencies.
//
// Each content file is the inside of <main>. Its first line is an HTML
// comment holding the page's title and description as JSON:
//   <!-- {"title": "...", "description": "..."} -->
import { readFile, writeFile, mkdir, cp, rm, readdir } from "node:fs/promises";

const languages = {
  en: { name: "English", prefix: "", home: "Kabelpost", privacy: "Privacy", terms: "Terms", contact: "Contact" },
  sv: { name: "Svenska", prefix: "/sv", home: "Kabelpost", privacy: "Integritet", terms: "Villkor", contact: "Kontakt" },
};

const esc = (s) =>
  String(s).replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);

function page({ lang, slug, title, description, main }) {
  const l = languages[lang];
  // No trailing slashes: "/sv", "/privacy" (html_handling in wrangler.jsonc).
  const at = (prefix, s) => (s === "index" ? prefix || "/" : `${prefix}/${s}`);
  const path = (s) => at(l.prefix, s);
  const other = Object.entries(languages).find(([code]) => code !== lang);
  const otherPath = at(other[1].prefix, slug);
  const nav = ["privacy", "terms"]
    .map((s) => `<a href="${path(s)}"${s === slug ? ' aria-current="page"' : ""}>${esc(l[s])}</a>`)
    .join("\n        ");

  return `<!doctype html>
<html lang="${lang}">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>${esc(title)}</title>
  <meta name="description" content="${esc(description)}">
  <meta name="theme-color" content="#f5f7f9" media="(prefers-color-scheme: light)">
  <meta name="theme-color" content="#0d1117" media="(prefers-color-scheme: dark)">
  <link rel="icon" href="/favicon.svg" type="image/svg+xml">
  <link rel="alternate" hreflang="${other[0]}" href="https://kabelpost.nagel.se${otherPath}">
  <link rel="stylesheet" href="/style.css">
</head>
<body>
  <header class="top">
    <a class="brand" href="${path("index")}"><img src="/favicon.svg" alt="" width="24" height="24"> Kabelpost</a>
    <nav>
        ${nav}
        <a href="${otherPath}" hreflang="${other[0]}" lang="${other[0]}">${esc(other[1].name)}</a>
    </nav>
  </header>
  <main>
${main}
  </main>
  <footer>
    <p>${esc(l.contact)}: <a href="mailto:kabelpost@nagel.se">kabelpost@nagel.se</a> · <a href="https://nagel.se/">nagel.se</a></p>
  </footer>
</body>
</html>
`;
}

await rm("dist", { recursive: true, force: true });
await mkdir("dist", { recursive: true });
await cp("static", "dist", { recursive: true });

for (const lang of Object.keys(languages)) {
  const folder = `content/${lang}`;
  for (const file of (await readdir(folder)).filter((f) => f.endsWith(".html"))) {
    const slug = file.replace(/\.html$/, "");
    const text = await readFile(`${folder}/${file}`, "utf8");
    const match = text.match(/^<!--\s*(\{.*?\})\s*-->\r?\n/s);
    if (!match) throw new Error(`${folder}/${file}: first line must be <!-- {"title": ..., "description": ...} -->`);
    const meta = JSON.parse(match[1]);
    const html = page({ lang, slug, ...meta, main: text.slice(match[0].length) });

    // /privacy is served from privacy/index.html, so links need no .html.
    const prefix = languages[lang].prefix.replace(/^\//, "");
    const dir = ["dist", prefix, slug === "index" || slug === "404" ? "" : slug].filter(Boolean).join("/");
    await mkdir(dir, { recursive: true });
    await writeFile(`${dir}/${slug === "404" ? "404.html" : "index.html"}`, html);
  }
}

console.log("built dist/");
