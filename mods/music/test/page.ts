// The script of assets/phone.html as it is, with a small stand-in for the browser around it.
import { readFileSync } from "node:fs";
import vm from "node:vm";

type Listener = (e: object) => void;

function element() {
  const heard = new Map<string, Listener[]>();
  const e = { hidden: false, className: "", textContent: "", value: "0", checked: false, disabled: false, dataset: {} as Record<string, string>, style: { setProperty() {} }, inside: [] as object[],
    onclick: undefined as Listener | undefined, onerror: undefined as Listener | undefined, onseeked: undefined as Listener | undefined, onloadedmetadata: undefined as Listener | undefined,
    // like an iPhone it opens only a film of which it is told the type, and the first pictures drawn of it are empty
    from: "", drawn: 0, duration: Infinity, get src() { return e.from; },
    set src(type: string) { e.from = type; setTimeout(() => (type.startsWith("video/") ? e.onloadedmetadata : e.onerror)?.({}), 1).unref(); },
    set currentTime(_: number) { setTimeout(() => e.onseeked?.({}), 1).unref(); },
    getContext: () => ({ clearRect() {}, drawImage() { e.drawn++; }, getImageData: () => ({ data: [0, 0, 0, e.drawn < 3 ? 0 : 255] }) }), toDataURL: () => e.drawn < 3 ? "black" : "a picture",
    setAttribute() {}, removeAttribute() {}, load() {}, play: async () => {},
    append(...of: object[]) { e.inside.push(...of); }, replaceChildren(...of: object[]) { e.inside = of; },
    addEventListener(what: string, f: Listener) { heard.set(what, [...heard.get(what) ?? [], f]); }, click() { e.fire("click"); },
    fire(what: string, at: object = {}) { for (const f of [...heard.get(what) ?? [], ...what === "click" && e.onclick ? [e.onclick] : []]) f({ target: e, preventDefault() {}, ...at }); } };
  return e;
}

const same = (v: unknown) => v instanceof Blob ? v : structuredClone(v);

/** What a phone's browser keeps of a page for its next visit. */
export class Disk {
  local: Record<string, string> = {};
  all = { films: new Map<string, unknown>(), parts: new Map<string, unknown>() };
  /** no room for any part of a film */
  full = false;
  cut = new Map<unknown, Blob>();

  /** as much of IndexedDB as the page uses; its keys are JSON */
  get indexedDB() {
    const later = (o: object, ...what: string[]) => { setTimeout(() => { for (const w of what) (o as Record<string, (() => void) | undefined>)[w]?.(); }, 1).unref(); };
    const result = { createObjectStore() {}, transaction: (name: "films" | "parts") => {
      const all = this.all[name], t = { error: null as object | null, objectStore: () => store }, some = (of: string) => [...all.keys()].filter((k) => k.startsWith(of));
      const store = {
        put: (value: { id: number }, key: unknown = value.id) => {
          if (this.full && value instanceof Blob) t.error = { name: "QuotaExceededError" };
          else all.set(JSON.stringify(key), same(this.cut.get(value) ?? value));    // of a piece of a file Safari writes down the whole file
          return {};
        },
        getAll: (of = "") => ({ result: some(of).map((k) => same(all.get(k))) }),
        delete: (of: string | number) => { for (const k of some(String(of))) all.delete(k); return {}; },
      };
      setTimeout(() => later(t, t.error ? "onabort" : "oncomplete"), 0).unref();
      return t;
    } };
    return { open: () => { const q = { result }; later(q, "onupgradeneeded", "onsuccess"); return q; } };
  }
}

/** The page at `path`, opened from `base`. `net` stands between it and the goggles, on the way there and back: it may wait, or fail.
 *  The page's own waits are `hurry` times shorter. `disk`: null for a browser that keeps nothing. `app`: opened from the home screen. */
export function openPage(path: string, base: string, net: (to: string, back: boolean) => Promise<void> = async () => {}, hurry = 1, disk: Disk | null = new Disk(), app = false) {
  const all = new Map<string, ReturnType<typeof element>>(), timers = new Set<NodeJS.Timeout>();
  const $ = (id: string) => all.get(id) ?? all.set(id, element()).get(id)!;
  const keep = (t: NodeJS.Timeout) => { timers.add(t); return t.unref(); };       // a test that fails leaves its page open
  let closed = false, reloads = 0;
  $("remote").hidden = true;
  const html = readFileSync(path, "utf8");
  vm.runInNewContext(/<script>([^]*)<\/script>/.exec(html)![1]!, {
    document: { getElementById: $, documentElement: { dataset: { page: /data-page="(\w+)"/.exec(html)![1] } }, querySelectorAll: () => [], createElement: element, title: "" }, performance, AbortSignal, TextEncoder, encodeURIComponent, Blob,
    navigator: { userAgent: "" }, matchMedia: () => ({ matches: app }), URL: { createObjectURL: (of: Blob) => String(of.type), revokeObjectURL() {} }, Image: element, location: { reload() { reloads++; } },
    localStorage: disk?.local, indexedDB: disk?.indexedDB, IDBKeyRange: { bound: ([id]: [number]) => `[${id},` }, clearTimeout,
    setTimeout: (f: () => void, ms: number) => keep(setTimeout(f, ms / hurry)), setInterval: (f: () => void, ms: number) => keep(setInterval(f, ms / hurry)),
    fetch: async (to: string, init: RequestInit) => {
      try {
        await net(to, false);
        const answer = await fetch(new URL(to, base), init);
        await net(to, true);
        if (!closed) return answer;
      } catch (e) { if (!closed) throw e; }
      return new Promise(() => {});             // or a page that is closed would ask for ever
    },
  });
  type Row = { inside: [{ inside: [{ inside: [{ src: string }] }, { inside: { textContent: string }[] }]; click(): void }, { inside: { click(): void }[] }] };
  const row = (n: number) => $("films").inside[n] as Row;
  return {
    $,
    /** what a user reads: which part of the page is there, and what it says about a choice */
    get sees() { return [$("remote").hidden ? "shelf" : "remote", $("note").hidden ? "" : $("note").textContent]; },
    /** each film on the shelf, and what is said about it */
    get films() { return $("films").inside.map((_, n) => row(n).inside[0].inside[1].inside.map((e) => e.textContent).join(": ")); },
    get posters() { return $("films").inside.map((_, n) => row(n).inside[0].inside[0].inside[0].src); },
    /** how often it has asked for itself anew */
    get reloads() { return reloads; },
    tap(n: number) { row(n).inside[0].click(); },
    up(n: number) { row(n).inside[1].inside[0]!.click(); },
    remove(n: number) { row(n).inside[1].inside[1]!.click(); },
    choose(...files: File[]) {
      for (const f of files) { const slice = f.slice.bind(f); f.slice = (...a) => { const piece = slice(...a); disk?.cut.set(piece, f); return piece; }; }
      $("file").fire("change", { target: { files, value: "" } });
    },
    close() { closed = true; timers.forEach(clearTimeout); },
  };
}
