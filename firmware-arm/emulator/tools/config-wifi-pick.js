// The setup page in jsdom: its own script fills it from v.js, a network is
// picked in the list, and the form is sent as the browser sends it, fields
// in page order. Prints the query b.htm gets.  node config-wifi-pick.js
// <a.htm inflated> <v.js> <ssid to pick>
const fs = require("fs");
const { JSDOM } = require("jsdom");
const [page, vjs, pick] = process.argv.slice(2);
const html = fs.readFileSync(page, "latin1")
  .replace("<script src=v.js></script>", "<script>" + fs.readFileSync(vjs, "latin1") + "</script>");
const dom = new JSDOM(html, { runScripts: "dangerously" });
const f = dom.window.document.forms[0], w = f.elements.w;
if (![...w.options].some(o => o.value === pick)) { console.error("not in the list: " + pick); process.exit(2); }
console.error("before the pick: k=" + JSON.stringify(f.elements.k.value));
w.value = pick;
w.dispatchEvent(new dom.window.Event("change", { bubbles: true }));
console.log(new dom.window.URLSearchParams(new dom.window.FormData(f)).toString());
