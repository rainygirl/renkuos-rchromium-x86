// Exercises chrome.cookies (set, get, getAll, getAllCookieStores, remove,
// onChanged) once at startup, then opens done.html with the results in the
// URL fragment as JSON: the smoke test reads them from the DevTools target
// list (/json/list), so nothing has to listen on the host.
//
// A cookie set without `secure` belongs to http:// as well as https://, so
// host_permissions must be *://example.com/*, not https:// only. Nothing is
// fetched: example.com does not have to be reachable.
const out = {};
const events = [];
chrome.cookies.onChanged.addListener(i =>
  events.push((i.removed ? "removed:" : "set:") + i.cookie.name + ":" + i.cause));

function done() {
  chrome.tabs.create({url: chrome.runtime.getURL("done.html") + "#" +
    encodeURIComponent(JSON.stringify(out))});
}

(async () => {
  try {
    out.start = typeof chrome.cookies;
    const url = "https://example.com/";
    const s = await chrome.cookies.set({url, name: "rch", value: "v1",
      expirationDate: Date.now() / 1000 + 3600});
    out.set = s ? s.name + "=" + s.value + " domain=" + s.domain : String(s);
    const g = await chrome.cookies.get({url, name: "rch"});
    out.get = g ? g.value : String(g);
    const all = await chrome.cookies.getAll({domain: "example.com"});
    out.getAll = all.map(c => c.name).join(",");
    const stores = await chrome.cookies.getAllCookieStores();
    out.stores = stores.map(st => st.id + ":" + st.tabIds.length).join(",");
    await chrome.cookies.set({url, name: "rch", value: "v2"});
    const r = await chrome.cookies.remove({url, name: "rch"});
    out.remove = r ? r.name : String(r);
    const g2 = await chrome.cookies.get({url, name: "rch"});
    out.afterRemove = g2 === null ? "null" : JSON.stringify(g2);
    await new Promise(res => setTimeout(res, 1500));
    out.events = events.join("|");
    out.done = "ok";
  } catch (e) {
    out.error = String(e && (e.message || e));
  }
  done();
})();
