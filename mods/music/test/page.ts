// The script of assets/phone.html as it is, with a small stand-in for the browser around it.
import { readFileSync } from "node:fs";
import vm from "node:vm";

type Listener = (e: object) => void;

function element() {
  const heard = new Map<string, Listener[]>();
  return { hidden: false, textContent: "", value: "0", disabled: false, dataset: {} as Record<string, string>, style: { setProperty() {} },
    setAttribute() {}, play: async () => {}, addEventListener(what: string, f: Listener) { heard.set(what, [...heard.get(what) ?? [], f]); },
    fire(what: string, e: object = {}) { for (const f of heard.get(what) ?? []) f({ target: this, preventDefault() {}, ...e }); } };
}

/** The page at `path`, opened from `base`. `net` stands between it and the goggles, on the way there and back: it may wait, or fail.
 *  The page's own waits are `hurry` times shorter. */
export function openPage(path: string, base: string, net: (to: string, back: boolean) => Promise<void> = async () => {}, hurry = 1) {
  const all = new Map<string, ReturnType<typeof element>>(), timers = new Set<NodeJS.Timeout>();
  const $ = (id: string) => all.get(id) ?? all.set(id, element()).get(id)!;
  const keep = (t: NodeJS.Timeout) => { timers.add(t); return t.unref(); };       // a test that fails leaves its page open
  let closed = false;
  for (const id of ["remote", "ended", "foot"]) $(id).hidden = true;
  vm.runInNewContext(/<script>([^]*)<\/script>/.exec(readFileSync(path, "utf8"))![1]!, {
    document: { getElementById: $, querySelectorAll: () => [], title: "" }, performance, AbortSignal, TextEncoder, encodeURIComponent,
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
  return {
    $,
    /** what a user reads: which part of the page is there, and its words */
    get sees() { return [!$("choose").hidden ? "choose" : !$("ended").hidden ? "ended" : "remote", $("why").hidden || $("ended").hidden ? "" : $("why").textContent, $("note").textContent]; },
    choose(...files: File[]) { $("file").fire("change", { target: { files, value: "" } }); },
    close() { closed = true; timers.forEach(clearTimeout); },
  };
}
