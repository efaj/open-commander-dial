#!/usr/bin/env node
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { spawn } from 'node:child_process';
import vm from 'node:vm';

const indexPath = process.argv[2];
const simBin = process.argv[3];
assert(indexPath, 'Usage: test_web_ui_js.mjs <index.html> [sim_binary]');

const html = readFileSync(indexPath, 'utf8');

// 1. Static SVG sprite + copy verification
const symIds = new Set([...html.matchAll(/<symbol\b[^>]*\bid="([^"]+)"/g)].map(m => m[1]));
const useIds = [...html.matchAll(/<use\b[^>]*\bhref="#([^"]+)"/g)].map(m => m[1]);
assert(symIds.size >= 20, `Expected >=20 SVG symbols, got ${symIds.size}`);
for (const u of useIds) {
  assert(symIds.has(u), `Missing <symbol id="${u}"> for <use href="#${u}">`);
}
for (const reqText of [
  'Commander Tax', 'Partner Tax', 'Experience', 'Radiation',
  "City's Blessing", 'Max Speed', 'History', 'Copy Log', '<template'
]) {
  assert(html.includes(reqText), `Expected full label/markup "${reqText}"`);
}
for (const legacy of ['>POD<', '>CMDR<', '>CTR<', '>TBL<', '>LOG<', 'Tax P2', '[TBL]']) {
  assert(!html.includes(legacy), `Unexpected legacy string "${legacy}" in index.html`);
}

// 2. Minimal zero-dependency DOM + sessionStorage harness for running index.html script in vm
class FakeClassList {
  constructor(el) { this.el = el; this.set = new Set(); }
  _sync() { this.el._className = [...this.set].join(' '); }
  add(...names) { names.forEach(n => n && this.set.add(n)); this._sync(); }
  remove(...names) { names.forEach(n => this.set.delete(n)); this._sync(); }
  toggle(n, force) {
    const on = force === undefined ? !this.set.has(n) : Boolean(force);
    if (on) this.set.add(n); else this.set.delete(n);
    this._sync();
    return on;
  }
  contains(n) { return this.set.has(n); }
}

class FakeNode {
  constructor(tag, doc) {
    this.tagName = tag.toUpperCase();
    this.ownerDocument = doc;
    this.children = [];
    this.parentNode = null;
    this.attrs = {};
    this.style = {};
    this.listeners = {};
    this._className = '';
    this.classList = new FakeClassList(this);
    this._text = '';
    this.value = '';
    this._id = '';
    this.onclick = null;
  }
  get id() { return this._id; }
  set id(v) {
    this._id = String(v || '');
    if (this._id && this.ownerDocument) this.ownerDocument._byId.set(this._id, this);
  }
  get className() { return this._className; }
  set className(v) {
    this._className = String(v || '');
    this.classList.set = new Set(this._className.split(/\s+/).filter(Boolean));
  }
  get textContent() {
    if (this.children.length === 0) return this._text;
    return this._text + this.children.map(c => c.textContent).join('');
  }
  set textContent(v) { this._text = String(v ?? ''); this.children = []; }
  set innerHTML(v) {
    // Strip tags for simple inline text assignments like pinLbl.innerHTML
    this.children = [];
    this._text = String(v ?? '').replace(/<[^>]+>/g, '');
  }
  get innerHTML() { return this.textContent; }
  setAttribute(k, v) {
    const s = String(v);
    this.attrs[k] = s;
    if (k === 'id') { this.id = s; if (this.ownerDocument) this.ownerDocument._byId.set(s, this); }
    else if (k === 'class') { this.className = s; }
  }
  getAttribute(k) { return this.attrs[k] ?? null; }
  appendChild(c) {
    if (c.tagName === '#FRAGMENT') {
      c.children.forEach(k => this.appendChild(k));
      c.children = [];
      return c;
    }
    c.parentNode = this;
    this.children.push(c);
    return c;
  }
  append(...nodes) { nodes.forEach(n => this.appendChild(n)); }
  removeChild(c) { this.children = this.children.filter(x => x !== c); c.parentNode = null; }
  replaceChildren(...nodes) { this.children = []; this.append(...nodes); }
  addEventListener(ev, fn) { (this.listeners[ev] ||= []).push(fn); }
  dispatch(ev, payload = {}) {
    if (ev === 'click' && typeof this.onclick === 'function') this.onclick(payload);
    for (const fn of (this.listeners[ev] || [])) fn({ target: this, ...payload });
  }
  select() {}
  cloneNode(deep = false) {
    const copy = new FakeNode(this.tagName, this.ownerDocument);
    copy.id = this.id;
    copy.attrs = { ...this.attrs };
    copy.className = this._className;
    copy._text = this._text;
    copy.value = this.value;
    if (deep) this.children.forEach(ch => copy.appendChild(ch.cloneNode(true)));
    return copy;
  }
  querySelectorAll(sel) {
    const out = [];
    const match = (n) => {
      if (sel.startsWith('.')) {
        const parts = sel.slice(1).split('.');
        return parts.every(c => n.classList.contains(c));
      }
      if (sel.startsWith('#')) return n.id === sel.slice(1);
      return n.tagName.toLowerCase() === sel.toLowerCase();
    };
    const walk = (n) => {
      for (const ch of n.children) {
        if (match(ch)) out.push(ch);
        walk(ch);
      }
    };
    walk(this);
    return out;
  }
  querySelector(sel) { return this.querySelectorAll(sel)[0] || null; }
}

function buildDomFromHtml(srcHtml) {
  const doc = {
    _byId: new Map(),
    body: null,
    lastCopied: '',
    createElement(tag) { return new FakeNode(tag, doc); },
    createElementNS(_ns, tag) { return new FakeNode(tag, doc); },
    createDocumentFragment() { return new FakeNode('#fragment', doc); },
    getElementById(id) { return doc._byId.get(id) || null; },
    execCommand(cmd) {
      if (cmd !== 'copy') return false;
      const ta = doc.body.children.find(c => c.tagName === 'TEXTAREA');
      if (ta) { doc.lastCopied = ta.value; return true; }
      return false;
    }
  };
  doc.body = new FakeNode('body', doc);

  const bodyMatch = srcHtml.match(/<body>([\s\S]*)<script>/i);
  assert(bodyMatch, 'Could not find body markup');
  const bodyHtml = bodyMatch[1].replace(/<svg[^>]*>[\s\S]*?<\/svg>/i, '');

  const stack = [doc.body];
  const voidTags = new Set(['input', 'br', 'hr', 'img', 'meta', 'link', 'use', 'circle', 'rect', 'path', 'polygon']);
  const tagRe = /<\/?([a-zA-Z0-9-]+)([^>]*)>|([^<]+)/g;
  let m;
  while ((m = tagRe.exec(bodyHtml)) !== null) {
    if (m[3] !== undefined) {
      const txt = m[3].replace(/&rarr;/g, '\u2192').trim();
      if (txt) {
        const cur = stack[stack.length - 1];
        cur._text += (cur._text ? ' ' : '') + txt;
      }
      continue;
    }
    const full = m[0];
    const tag = m[1].toLowerCase();
    const attrStr = m[2] || '';
    const isClose = full.startsWith('</');
    const selfClose = full.endsWith('/>') || voidTags.has(tag);
    if (isClose) {
      while (stack.length > 1) {
        const popped = stack.pop();
        if (popped.tagName.toLowerCase() === tag) break;
      }
      continue;
    }
    const el = new FakeNode(tag, doc);
    for (const am of attrStr.matchAll(/([a-zA-Z0-9_-]+)="([^"]*)"/g)) {
      el.setAttribute(am[1], am[2]);
    }
    if (tag === 'template') el.content = new FakeNode('#fragment', doc);
    const top = stack[stack.length - 1];
    const targetParent = (top.tagName === 'TEMPLATE') ? top.content : top;
    targetParent.appendChild(el);
    if (!selfClose) stack.push(el);
  }
  return doc;
}

function createSessionStorage() {
  const map = new Map();
  return {
    get length() { return map.size; },
    key(i) { return [...map.keys()][i] ?? null; },
    getItem(k) { return map.has(k) ? map.get(k) : null; },
    setItem(k, v) { map.set(k, String(v)); },
    removeItem(k) { map.delete(k); }
  };
}

// 3. Unit test index.html JS client-side log filtering, labels, search, copy & sessionStorage
async function runClientVmTests() {
  const doc = buildDomFromHtml(html);
  const storage = createSessionStorage();
  const scriptMatch = html.match(/<script>([\s\S]*)<\/script>/i);
  assert(scriptMatch, 'Missing inline script in index.html');

  let fetchCalls = 0;
  let mockLogPages = [];
  let createdWs = null;
  let clipboardText = '';

  class MockWebSocket {
    constructor(url) {
      this.url = url;
      this.readyState = 1;
      this.sent = [];
      createdWs = this;
    }
    send(d) { this.sent.push(JSON.parse(d)); }
    close() {}
  }

  const sandbox = {
    document: doc,
    sessionStorage: storage,
    location: { protocol: 'http:', host: '192.168.1.50:8080', search: '?pin=4279' },
    URLSearchParams,
    WebSocket: MockWebSocket,
    performance: { now: () => 10000 },
    navigator: { clipboard: { writeText: async (t) => { clipboardText = t; } } },
    setInterval: () => 1,
    setTimeout: () => 1,
    prompt: () => null,
    confirm: () => true,
    fetch: async (url) => {
      fetchCalls++;
      const m = url.match(/since=(\d+)/);
      const since = m ? Number(m[1]) : 0;
      const page = mockLogPages.find(p => p.since === since) || { epoch: 1, latest_id: 0, entries: [], next_since: since, has_more: false };
      return { ok: true, json: async () => page };
    },
    Set, Map, Math, JSON, String, Number, Array, Object, Boolean
  };
  vm.createContext(sandbox);
  vm.runInContext(scriptMatch[1], sandbox);

  assert(createdWs, 'Client must initialize WebSocket on boot');
  const mixedEntries = [
    { id: 1, epoch: 1, t: 10, kind: 1, actor: 0, target: -1, sub: 0, old: 40, new: 33 },
    { id: 2, epoch: 1, t: 25, kind: 2, actor: 1, target: 0, sub: 0, old: 0, new: 5 },
    { id: 3, epoch: 1, t: 30, kind: 3, actor: 0, target: -1, sub: 6, old: 0, new: 3 },
    { id: 4, epoch: 1, t: 40, kind: 4, actor: 0, target: -1, sub: 0, old: -1, new: 0 },
    { id: 5, epoch: 1, t: 45, kind: 5, actor: -1, target: 1, sub: 0, old: 1, new: -1 },
    { id: 6, epoch: 1, t: 50, kind: 10, actor: 2, target: -1, sub: 20, old: 0, new: 17 },
    { id: 7, epoch: 1, t: 55, kind: 9, actor: 3, target: -1, sub: 2, old: 0, new: 1 },
    { id: 8, epoch: 1, t: 65, kind: 8, actor: 0, target: 1, sub: 0, old: 55, new: 1 }
  ];
  mockLogPages = [{ since: 0, epoch: 1, latest_id: 8, entries: mixedEntries, next_since: 8, has_more: false }];

  createdWs.onopen();
  await new Promise(r => setTimeout(r, 10));

  const stateMsg = {
    pod_id: 4279, epoch: 1, monarch: 0, init: -1, storm: 2, day_night: 1, log_head: 8,
    rng: { seat: 2, kind: 3, val: 17, stamp: 1 },
    turn: { seat: 0, paused: false, nonce: 1, base_sec: 0, live_sec: 12, stamp: 1 },
    seats: [
      { life: 33, poison: 3, tax: 2, tax_p: 1, energy: 0, rad: 2, exp: 3, ring: 2, spd: 4, bles: true, auto: true, prt: true, cmd: [0,5,0,0], cmd_p: [0,0,0,0] },
      { life: 40, poison: 0, tax: 0, tax_p: 0, energy: 0, rad: 0, exp: 0, ring: 0, spd: 0, bles: false, auto: true, prt: false, cmd: [0,0,0,0], cmd_p: [0,0,0,0] },
      { life: 40, poison: 0, tax: 0, tax_p: 0, energy: 0, rad: 0, exp: 0, ring: 0, spd: 0, bles: false, auto: true, prt: false, cmd: [0,0,0,0], cmd_p: [0,0,0,0] },
      { life: 40, poison: 0, tax: 0, tax_p: 0, energy: 0, rad: 0, exp: 0, ring: 0, spd: 0, bles: false, auto: true, prt: false, cmd: [0,0,0,0], cmd_p: [0,0,0,0] }
    ]
  };
  createdWs.onmessage({ data: JSON.stringify(stateMsg) });

  // Counters tab labels & highlights
  sandbox.setTab('ctr');
  const ctrPane = doc.getElementById('paneCtr');
  const ctrText = ctrPane.textContent;
  assert(ctrText.includes('Commander Tax') && ctrText.includes('2 casts (+4 mana)'), ctrText);
  assert(ctrText.includes('Partner Tax') && ctrText.includes('1 cast (+2 mana)'), ctrText);
  assert(ctrText.includes('4/4 \u00b7 Max Speed'), ctrText);
  assert(ctrText.includes('Experience') && ctrText.includes('Radiation'), ctrText);
  assert(ctrPane.querySelectorAll('.active').length >= 6, 'Expected active highlight on non-zero counters');
  assert(ctrPane.querySelectorAll('.pip.on').length === 6, 'Expected 2 ring + 4 speed lit pips');

  // Switch to History tab & ensure 0 extra fetches occur during filtering/searching
  sandbox.setTab('log');
  const fetchesBeforeFilter = fetchCalls;
  const listEl = doc.getElementById('logList');
  const countLbl = doc.getElementById('logCountLbl');
  assert.equal(countLbl.textContent, 'Showing 8 of 8 events');
  assert.equal(listEl.children.length, 8);

  // Player 1 filter matches both actor=0 (Life, Poison, Monarch, TurnPass) AND target=0 (P2->P1 Commander Damage)
  const pFilters = doc.getElementById('logPlayerFilters');
  const p1Btn = pFilters.children.find(b => b.textContent === 'Player 1');
  assert(p1Btn);
  p1Btn.dispatch('click');
  assert.equal(countLbl.textContent, 'Showing 5 of 8 events');
  assert(listEl.textContent.includes('Commander Damage'), 'Player 1 filter must include P2->P1 commander damage');
  assert(!listEl.textContent.includes('Rolled D20'), 'Player 1 filter must exclude P3 D20');

  // Table filter matches actor=-1 and prints "Table" (never "[TBL]")
  const tblBtn = pFilters.children.find(b => b.textContent === 'Table');
  tblBtn.dispatch('click');
  assert.equal(countLbl.textContent, 'Showing 1 of 8 events');
  assert(listEl.textContent.includes('Table') && listEl.textContent.includes('Initiative cleared'));
  assert(!listEl.textContent.includes('[TBL]'));

  // All seats + category filter checks
  pFilters.children.find(b => b.textContent === 'All').dispatch('click');
  const cFilters = doc.getElementById('logCatFilters');
  cFilters.children.find(b => b.textContent === 'Rolls & Turns').dispatch('click');
  assert.equal(countLbl.textContent, 'Showing 3 of 8 events');
  cFilters.children.find(b => b.textContent === 'Life').dispatch('click');
  assert.equal(countLbl.textContent, 'Showing 1 of 8 events');
  cFilters.children.find(b => b.textContent === 'Commander').dispatch('click');
  assert.equal(countLbl.textContent, 'Showing 1 of 8 events');
  cFilters.children.find(b => b.textContent === 'Counters').dispatch('click');
  assert.equal(countLbl.textContent, 'Showing 1 of 8 events');
  cFilters.children.find(b => b.textContent === 'Designations').dispatch('click');
  assert.equal(countLbl.textContent, 'Showing 2 of 8 events');
  cFilters.children.find(b => b.textContent === 'All').dispatch('click');

  // Live instant search checks
  const searchIn = doc.getElementById('logSearch');
  const searchClr = doc.getElementById('logClearBtn');
  searchIn.value = 'monarch';
  searchIn.dispatch('input');
  assert.equal(countLbl.textContent, 'Showing 1 of 8 events');
  assert(!searchClr.classList.contains('hide'));

  searchIn.value = '-7';
  searchIn.dispatch('input');
  assert.equal(countLbl.textContent, 'Showing 1 of 8 events');
  assert(listEl.textContent.includes('Life 40 \u2192 33'));

  searchIn.value = 'heads';
  searchIn.dispatch('input');
  assert.equal(countLbl.textContent, 'Showing 1 of 8 events');

  searchClr.dispatch('click');
  assert.equal(countLbl.textContent, 'Showing 8 of 8 events');

  // Zero network calls during all client-side filtering/searching
  assert.equal(fetchCalls, fetchesBeforeFilter, 'Log filter/search must make 0 HTTP requests');

  // Copy Log button
  await sandbox.copyFilteredLog();
  assert(clipboardText.includes('Player 2 -> Player 1: Commander Damage 0 \u2192 5 (+5)'));
  assert(clipboardText.includes('Player 1: Life 40 \u2192 33 (-7)'));

  // SessionStorage deduplication beyond 256-entry ring buffer wraparound
  for (let i = 9; i <= 320; i++) {
    createdWs.onmessage({
      data: JSON.stringify({ op: 'log', id: i, epoch: 1, t: 70 + i, kind: 10, actor: 0, target: -1, sub: 20, old: 0, new: (i % 20) + 1 })
    });
  }
  assert.equal(countLbl.textContent, 'Showing 320 of 320 events');
  // Simulate dial's 256-entry ring buffer wrapping (only IDs 65..320 still on device) + page fetch
  createdWs.onmessage({
    data: JSON.stringify({ op: 'log', id: 320, epoch: 1, t: 390, kind: 10, actor: 0, target: -1, sub: 20, old: 0, new: 1 })
  });
  assert.equal(countLbl.textContent, 'Showing 320 of 320 events', 'Duplicate ID must be deduplicated');
  assert(storage.getItem('ocd_logs_4279_1') !== null);

  // Epoch bump (1 -> 2) clears old sessionStorage logs automatically
  mockLogPages = [{ since: 0, epoch: 2, latest_id: 1, entries: [{ id: 1, epoch: 2, t: 0, kind: 12, actor: -1, target: -1, sub: 4, old: 0, new: 40 }], next_since: 1, has_more: false }];
  createdWs.onmessage({ data: JSON.stringify({ ...stateMsg, epoch: 2, log_head: 1 }) });
  await new Promise(r => setTimeout(r, 10));
  assert.equal(storage.getItem('ocd_logs_4279_1'), null, 'Old epoch logs must be wiped from sessionStorage');
  assert.equal(countLbl.textContent, 'Showing 1 of 1 events');

  // Custom owner + guest seat profiles & deck names propagate across Hub, Pod, Commander & History search
  const namedSeats = stateMsg.seats.map((s, idx) => {
    if (idx === 0) return { ...s, name: 'Emmanuel', tag: 'EMMA', color: 4, deck: 'Tasigur', mana: 22, owner: 101, guest: false };
    if (idx === 1) return { ...s, name: 'GuestKai', tag: 'KAI', color: 5, deck: 'Atraxa', mana: 15, owner: 0, guest: true };
    return { ...s, owner: 0, guest: false };
  });
  sandbox.setTab('pod');
  createdWs.onmessage({ data: JSON.stringify({ ...stateMsg, epoch: 2, log_head: 2, seats: namedSeats }) });
  createdWs.onmessage({
    data: JSON.stringify({ op: 'log', id: 2, epoch: 2, t: 15, kind: 2, actor: 1, target: 0, sub: 0, old: 0, new: 6 })
  });
  assert.equal(doc.getElementById('turnLbl').textContent, 'Turn \u00b7 Emmanuel');
  assert.equal(doc.getElementById('seatTitle').textContent, 'Emmanuel');
  assert(doc.getElementById('hubDeck').textContent.includes('Tasigur'), 'Hero hub must display active deck');

  const podSeatsEl = doc.getElementById('podSeats');
  assert.equal(podSeatsEl.children.length, 4);
  const p0Card = podSeatsEl.children[0];
  const p1Card = podSeatsEl.children[1];
  assert(p0Card.textContent.includes('Emmanuel') && p0Card.textContent.includes('Tasigur'));
  assert(!p0Card.querySelectorAll('button').some(b => b.textContent === 'Edit'), 'Physical owner seat must not show guest Edit');
  assert(p1Card.textContent.includes('GuestKai') && p1Card.textContent.includes('Atraxa'));
  assert(p1Card.querySelectorAll('button').some(b => b.textContent === 'Edit'), 'Unclaimed guest seat must show Edit');

  sandbox.setTab('cmd');
  const cmdText = doc.getElementById('paneCmd').textContent;
  assert(cmdText.includes('Commander Damage to Emmanuel'), cmdText);
  assert(cmdText.includes('From GuestKai:'), cmdText);

  sandbox.setTab('log');
  const fetchesBeforeNamedFilter = fetchCalls;
  const namedFilters = doc.getElementById('logPlayerFilters');
  const emmaBtn = namedFilters.children.find(b => b.textContent === 'Emmanuel');
  assert(emmaBtn, 'Player filter pill must use custom nickname Emmanuel');
  emmaBtn.dispatch('click');
  assert.equal(countLbl.textContent, 'Showing 1 of 2 events');
  assert(listEl.textContent.includes('GuestKai') && listEl.textContent.includes('Emmanuel'));

  namedFilters.children.find(b => b.textContent === 'All').dispatch('click');
  searchIn.value = 'emmanuel';
  searchIn.dispatch('input');
  assert.equal(countLbl.textContent, 'Showing 1 of 2 events');
  searchIn.value = 'tasigur';
  searchIn.dispatch('input');
  assert.equal(countLbl.textContent, 'Showing 1 of 2 events');
  searchClr.dispatch('click');
  assert.equal(fetchCalls, fetchesBeforeNamedFilter, 'Named log filter/search must make 0 HTTP requests');

  // Table tab New Game selector: choose 5P + 30 starting life -> Start New Game
  sandbox.setTab('tbl');
  const tblPane = doc.getElementById('paneTbl');
  tblPane.querySelectorAll('button').find(b => b.textContent === '5P').dispatch('click');
  tblPane.querySelectorAll('button').find(b => b.textContent === '30').dispatch('click');
  assert(doc.getElementById('paneTbl').textContent.includes('5 Players \u00b7 30 Life'));
  const sentBeforeReset = createdWs.sent.length;
  doc.getElementById('startNewGameBtn').dispatch('click');
  assert.equal(createdWs.sent.length, sentBeforeReset + 1);
  assert.deepEqual(createdWs.sent[sentBeforeReset], { op: 'reset', seats: 5, life: 30 });
}

// 4. Live E2E check against spawned sim_sdl2 HTTP + WebSocket server
async function runLiveSimWsCheck() {
  if (!simBin) return;
  const sim = spawn(simBin, [
    '--seat', '0', '--res', '360', '--pin', '7391',
    '--host', '--ws-server', '--http-port', '0', '--udp-port', '45979', '--headless-ticks', '250'
  ], {
    stdio: ['ignore', 'pipe', 'pipe'],
    env: { ...process.env, SDL_VIDEODRIVER: 'dummy', SDL_AUDIODRIVER: 'dummy' }
  });

  try {
    let stdout = '';
    let stderr = '';
    sim.stderr.on('data', (chunk) => {
      stderr += chunk.toString();
    });
    const qrPort = await new Promise((resolve, reject) => {
      const timer = setTimeout(() => reject(new Error(`Timeout waiting for sim HTTP port: stdout=${stdout} stderr=${stderr}`)), 15000);
      sim.on('exit', (code, sig) => {
        clearTimeout(timer);
        reject(new Error(`sim exited early code=${code} sig=${sig}\nstdout:${stdout}\nstderr:${stderr}`));
      });
      sim.stdout.on('data', (chunk) => {
        stdout += chunk.toString();
        const m = stdout.match(/HTTP\/WS listening on [^:]+:(\d+)/);
        if (m) {
          clearTimeout(timer);
          resolve(Number(m[1]));
        }
      });
    });

    const htmlResp = await fetch(`http://127.0.0.1:${qrPort}/`);
    assert.equal(htmlResp.status, 200);
    const body = await htmlResp.text();
    assert(body.includes('Commander Tax') && body.includes('<symbol'));

    const wsLogs = [];
    await new Promise((resolve, reject) => {
      const ws = new WebSocket(`ws://127.0.0.1:${qrPort}/ws?pin=7391`);
      const timer = setTimeout(() => reject(new Error('Timeout waiting for live structured WS log')), 4000);
      let sent = false;
      ws.onmessage = (ev) => {
        const msg = JSON.parse(ev.data);
        if (msg.seats && !sent) {
          sent = true;
          ws.send(JSON.stringify({ op: 'set', seat: 0, field: 'life', sub: 0, val: 35 }));
          ws.send(JSON.stringify({ op: 'rng', seat: 1, kind: 'd20' }));
        } else if (msg.op === 'log') {
          wsLogs.push(msg);
          if (msg.kind === 10 && msg.actor === 1 && msg.sub === 20) {
            clearTimeout(timer);
            ws.close();
            resolve();
          }
        }
      };
      ws.onerror = reject;
    });

    assert(wsLogs.some(x => x.kind === 1 && x.actor === 0 && x.old === 40 && x.new === 35));
    const logResp = await fetch(`http://127.0.0.1:${qrPort}/api/log?since=0&limit=32&pin=7391`);
    assert.equal(logResp.status, 200);
    const page = await logResp.json();
    assert(page.entries.some(x => x.kind === 10 && x.actor === 1 && x.sub === 20));
  } finally {
    sim.kill();
  }
}

await runClientVmTests();
await runLiveSimWsCheck();
console.log('test_web_ui_js: ALL CLIENT JS + LIVE WS CHECKS PASSED');
