// Two pages side by side, Naboot's on the left and the bridge's on the
// right, each in a frame of the same width, at a phone's width and at a
// desktop's (v1-bridge-portal-shots.sh).
//   node shot.js DIR OUT name=left.html,right.html[,open] ...
const puppeteer = require("puppeteer-core");
const [dir, out, ...pairs] = process.argv.slice(2);
(async () => {
  const b = await puppeteer.launch({executablePath: process.env.CHROME, args: ["--no-sandbox", "--allow-file-access-from-files"]});
  const p = await b.newPage();
  for (const pair of pairs) {
    const [name, files] = pair.split("=");
    const [left, right, open] = files.split(",");
    for (const [kind, w, scale] of [["phone", 390, 2], ["desktop", 900, 1]]) {
      await p.setViewport({width: 2 * w + 36, height: 600, deviceScaleFactor: scale});
      require("fs").writeFileSync("/tmp/pair.html", `<body style="margin:0;background:#333;font:13px sans-serif;color:#ddd">
        <div style="display:flex;gap:12px;padding:12px">` + [["Naboot (v2), firmware-arm/pages", left], ["v1 bridge, as served in QEMU", right]]
        .map(([t, f]) => `<div><div style="padding:0 0 6px">${t}: ${f}</div><iframe src="file://${dir}/${f}" style="width:${w}px;height:600px;border:0;display:block"></iframe></div>`)
        .join("") + "</div>");
      await p.goto("file:///tmp/pair.html", {waitUntil: "load"});
      let h = 0;
      for (const f of p.frames().slice(1)) {
        if (open) await f.evaluate(() => document.querySelectorAll("details").forEach(d => { d.open = true; }));
        h = Math.max(h, await f.evaluate(() => document.documentElement.scrollHeight));
      }
      await p.evaluate(h => document.querySelectorAll("iframe").forEach(f => { f.style.height = h + "px"; }), h);
      await p.screenshot({path: `${out}/${name}-${kind}.png`, fullPage: true});
    }
  }
  await b.close();
})().catch(e => { console.error(e); process.exit(1); });
