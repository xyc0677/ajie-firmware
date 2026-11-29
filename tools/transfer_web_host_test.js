/* SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 * 执行真实网页脚本，模拟网络与DOM验证用户流程。/ Run the actual webpage script with network and DOM boundaries mocked.
 */
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const source = fs.readFileSync('components/read_pico_transfer/upload.html', 'utf8').match(/<script>([\s\S]*?)<\/script>/)[1];
const flush = () => new Promise(resolve => setImmediate(resolve));

async function setup({existing = false, confirmations = [], responses = [], deleteResponse = {ok: true}, fontsEnabled = true, bookLimit = 0, saverEnabled = false, prompts = [], postResponse = null, routes = {}} = {}) {
  const all = [];
  class Element {
    constructor(tag = '') { this.tag = tag; this.children = []; this.dataset = {}; this.attrs = {}; this.value = ''; all.push(this); }
    setAttribute(k, v) { this.attrs[k] = String(v); }
    set textContent(text) { this.text = String(text); this.children = []; }
    get textContent() { return this.text || ''; }
    set innerHTML(_) { throw Error('Untrusted text must not use innerHTML'); }
    append(...children) { this.children.push(...children); }
    replaceChildren(...children) { this.children = children; }
    getContext() { return canvas2d; }
    toBlob(done) { done({size: 1}); }
  }
  // 最小 2D 画布：记录 fillText，其余调用忽略。/ Minimal 2D canvas: records fillText, ignores other calls.
  const canvas2d = new Proxy({}, {get: (o, k) => k in o ? o[k] : k === 'measureText' ? t => ({width: String(t).length * 10})
    : (...a) => { if (k === 'fillText') state.drawn.push(a[0]); }, set: (o, k, v) => { o[k] = v; return true; }});
  const nodes = new Map();
  const document = {getElementById(id) { if (!nodes.has(id)) nodes.set(id, new Element()); return nodes.get(id); },
    createElement(tag) { return new Element(tag); }, createElementNS(ns, tag) { return new Element(tag); }, querySelectorAll() { return all.filter(e => e.dataset.mutate); }};
  const state = {sent: [], requested: [], deleted: 0, retried: 0, retryURLs: [], bodies: [], timers: [], drawn: []};
  const policy = {mode: 'ap', root: '/sdcard/books', free_bytes: 100000000, file_limit: bookLimit, wifi_configured: false,
    fonts_enabled: fontsEnabled, font_root: '/sdcard/fonts', font_limit: 33554432,
    screensaver_enabled: saverEnabled, screensaver_root: '/sdcard/screensaver', screensaver_limit: 2097152, firmware: 'AJie', version: '0.1.0'};
  const fetch = async (url, options = {}) => {
    state.requested.push(url);
    let status = 200, body;
    const route = routes[url] || Object.entries(routes).find(([k]) => k.endsWith('*') && url.startsWith(k.slice(0, -1)))?.[1];
    if (route) {
      if (options.body) state.bodies.push({url, method: options.method, body: JSON.parse(options.body), type: options.headers && options.headers['Content-Type']});
      const r = typeof route === 'function' ? route(url, options) : route;
      return {ok: r.status === 200, status: r.status, json: async () => r.body};
    }
    if (url === '/info') body = policy;
    else if (options.method === 'DELETE') { ++state.deleted; body = deleteResponse; if (body.progress_cleanup_failed) status = 500; }
    else if (options.method === 'POST') { ++state.retried; state.retryURLs.push(url); body = postResponse ? postResponse.body : {ok: true}; if (postResponse) status = postResponse.status; }
    else if (url.startsWith('/books?name=') || url.startsWith('/fonts?name=')) { status = existing ? 200 : 404; body = existing ? {item: {name: 'same.txt', size: 10}} : {error: '不存在'}; }
    else body = {root: '/sdcard/books', root_label: 'TF 卡', items: [], total: 0, pages: 0};
    return {ok: status === 200, status, json: async () => body};
  };
  class XHR {
    constructor() { this.upload = {}; }
    open(method, url) { this.url = url; assert.equal(method, 'PUT'); }
    send(file) {
      state.sent.push(this.url);
      this.upload.onprogress({loaded: file.size / 2, total: file.size});
      const response = responses.shift() || {status: 200, body: {ok: true}};
      if (response === 'pending') return;
      queueMicrotask(() => {
        if (response === 'error') return this.onerror();
        this.status = response.status; this.responseText = JSON.stringify(response.body); this.onload();
      });
    }
    abort() { this.onabort(); }
  }
  const setTimeout = f => { state.timers.push(f); return state.timers.length; };
  const context = vm.createContext({document, fetch, XMLHttpRequest: XHR, TextEncoder, Date, setTimeout, clearTimeout() {}, URL: {createObjectURL: () => 'blob:poster', revokeObjectURL() {}},
    confirm: () => confirmations.length ? confirmations.shift() : true, prompt: () => prompts.shift()});
  vm.runInContext(source, context); await flush(); await flush();
  const file = {name: '<book & test>.txt', size: 5000000};
  function item(name = file.name, kind = 'book') { return {file: {...file, name}, row: new Element(), kind}; }
  async function run(items) { context.testItems = items; return vm.runInContext('run(testItems)', context); }
  const timers = async () => { for (const f of state.timers.splice(0)) await f(); await flush(); };
  return {context, nodes, state, item, run, timers};
}

(async () => {
  let t = await setup({existing: true, confirmations: [false]});
  let item = t.item(); await t.run([item]); assert.match(item.row.textContent, /跳过/); assert.equal(t.state.sent.length, 0);
  t = await setup({existing: true, confirmations: [true]}); item = t.item(); await t.run([item]);
  assert.match(t.state.sent[0], /overwrite=1/); assert.match(item.row.textContent, /已保存/);
  t = await setup({confirmations: [false], responses: [{status: 409, body: {conflict: true}}]});
  item = t.item(); await t.run([item]); assert.match(item.row.textContent, /跳过/); assert.equal(t.state.sent.length, 1);
  t = await setup({responses: ['error', {status: 200, body: {ok: true}}]});
  item = t.item(); await t.run([item]); assert.match(item.row.textContent, /网络中断/);
  await item.row.children.find(b => b.textContent === '重试此文件').onclick(); assert.match(item.row.textContent, /已保存/); assert.equal(t.state.sent.length, 2);
  t = await setup({responses: ['pending']}); const items = [t.item('first.txt'), t.item('second.txt')];
  const pending = t.run(items); await flush(); t.nodes.get('cancel').onclick(); await pending;
  assert.equal(t.state.sent.length, 1); assert.match(items[0].row.textContent, /取消/); assert.match(items[1].row.textContent, /未上传/);
  t = await setup({responses: [{status: 500, body: {committed: true, progress_cleanup_failed: true, error: '文件已保存，但旧阅读进度清理失败'}}]});
  item = t.item(); await t.run([item]); assert.match(item.row.textContent, /已保存/);
  await item.row.children.find(b => b.textContent === '重试清理阅读进度').onclick();
  assert.equal(t.state.sent.length, 1); assert.equal(t.state.retried, 1);
  t = await setup({responses: [{status: 500, body: {committed: true, progress_cleanup_failed: true, name: 'Actual.txt', error: '清理失败'}}]});
  item = t.item('actual.txt'); await t.run([item]);
  await item.row.children.find(b => b.textContent === '重试清理阅读进度').onclick();
  assert.match(t.state.retryURLs[0], /name=Actual\.txt&/);
  t = await setup({deleteResponse: {deleted: true, progress_cleanup_failed: true, name: 'Actual.txt', error: '清理失败'}});
  item = t.item('actual.txt'); t.context.testBook = item.file; t.context.testRow = item.row;
  await vm.runInContext('removeBook(testBook,testRow)', t.context);
  const notice = t.nodes.get('results').children[0];
  await notice.children.find(b => b.textContent === '重试清理阅读进度').onclick();
  assert.match(t.state.retryURLs[0], /name=Actual\.txt&/);
  t = await setup({responses: [{status: 200, body: {ok: true, committed: true, storage_cleanup_failed: true, warning: '旧书备份已保留，请勿重复上传'}}]});
  item = t.item(); await t.run([item]); assert.match(item.row.textContent, /已保存.*备份已保留/);
  assert.equal(t.state.sent.length, 1); assert.equal(item.row.children.length, 0);
  t = await setup({confirmations: [false, true]}); item = t.item(); t.context.testBook = item.file; t.context.testRow = item.row;
  await vm.runInContext('removeBook(testBook,testRow)', t.context); assert.equal(t.state.deleted, 0);
  await vm.runInContext('removeBook(testBook,testRow)', t.context); assert.equal(t.state.deleted, 1);
  t = await setup({bookLimit: 1048576}); item = t.item('FullChinese.ttf', 'font');
  await t.run([item]); assert.match(t.state.sent[0], /^\/fonts\?name=FullChinese.ttf$/);
  assert(t.state.requested.some(u => u === '/fonts?name=FullChinese.ttf'));
  assert.match(item.row.textContent, /已保存.*字体/); assert.equal(t.state.retried, 0);
  t = await setup({fontsEnabled: false}); item = t.item('Font.ttf', 'font'); await t.run([item]);
  assert.match(item.row.textContent, /TF 卡/); assert.equal(t.state.sent.length, 0); assert(t.nodes.get('sendFonts').disabled);
  t = await setup(); item = t.item('Font.otf', 'font'); await t.run([item]);
  assert.match(item.row.textContent, /仅支持 TTF/); assert.equal(t.state.sent.length, 0);
  item = t.item('Huge.ttf', 'font'); item.file.size = 33554433; await t.run([item]);
  assert.match(item.row.textContent, /超过单文件/); assert.equal(t.state.sent.length, 0);
  t = await setup({existing: true, confirmations: [false]}); item = t.item('Font.ttf', 'font'); await t.run([item]);
  assert.match(item.row.textContent, /已跳过/); assert.equal(t.state.sent.length, 0);
  t = await setup({existing: true, confirmations: [true]}); item = t.item('Font.ttf', 'font'); await t.run([item]);
  assert.match(t.state.sent[0], /^\/fonts\?.*overwrite=1/);
  t = await setup({responses: [{status: 422, body: {error: '字体校验失败'}}, {status: 200, body: {ok: true}}]});
  item = t.item('Font.ttf', 'font'); await t.run([item]); assert.match(item.row.textContent, /校验失败/);
  await item.row.children.find(b => b.textContent === '重试此文件').onclick();
  assert(t.state.sent.every(u => u.startsWith('/fonts?'))); assert.match(item.row.textContent, /已保存/);
  t = await setup({responses: ['pending']}); const fonts = [t.item('One.ttf', 'font'), t.item('Two.ttf', 'font')];
  const fontPending = t.run(fonts); await flush(); t.nodes.get('cancel').onclick(); await fontPending;
  assert.equal(t.state.sent.length, 1); assert.match(fonts[1].row.textContent, /未上传/);
  // 新页：改名、排序、屏保上传、移除队列项与忙时排队。/ New page: rename, sort, screensaver upload, removing queued items and backlog.
  assert(t.state.requested.some(u => /^\/books\?page=0&q=&sort=/.test(u)));
  t = await setup({prompts: ['新名字', 'a/b', '']}); t.context.testBook = {name: '旧书.epub', size: 10}; t.context.testRow = t.item().row;
  await vm.runInContext('renameBook(testBook,testRow)', t.context);
  assert.equal(t.state.retryURLs[0], '/books?name=' + encodeURIComponent('旧书.epub') + '&action=rename&to=' + encodeURIComponent('新名字.epub'));
  await vm.runInContext('renameBook(testBook,testRow)', t.context); assert.equal(t.state.retried, 1);
  assert.match(t.context.testRow.children.at(-1).textContent, /不能含/);
  await vm.runInContext('renameBook(testBook,testRow)', t.context); assert.equal(t.state.retried, 1);
  t = await setup({prompts: ['重名'], postResponse: {status: 409, body: {error: '已有同名图书，请换一个名字', conflict: true}}});
  t.context.testBook = {name: 'a.txt', size: 1}; t.context.testRow = t.item().row;
  await vm.runInContext('renameBook(testBook,testRow)', t.context); assert.match(t.context.testRow.children.at(-1).textContent, /已有同名/);
  t = await setup({prompts: ['新'], postResponse: {status: 500, body: {ok: false, progress_cleanup_failed: true, name: '新.txt', error: '清理失败'}}});
  t.context.testBook = {name: 'a.txt', size: 1}; t.context.testRow = t.item().row;
  await vm.runInContext('renameBook(testBook,testRow)', t.context);
  await t.nodes.get('results').children[0].children.find(b => b.textContent === '重试清理阅读进度').onclick();
  assert.match(t.state.retryURLs[1], /name=%E6%96%B0\.txt&action=retry_progress/);
  t = await setup({saverEnabled: true}); item = t.item('pic.jpg', 'saver'); item.file.size = 150000; const before = t.state.requested.length;
  await t.run([item]); assert.equal(t.state.sent[0], '/screensaver?name=pic.jpg'); assert.match(item.row.textContent, /已保存/);
  assert(!t.state.requested.slice(before).some(u => u.startsWith('/screensaver?name=')));
  assert(t.state.requested.slice(before).includes('/screensaver'));
  item = t.item('big.jpg', 'saver'); item.file.size = 2097153; await t.run([item]); assert.match(item.row.textContent, /超过单文件/);
  item = t.item('x.gif', 'saver'); await t.run([item]); assert.match(item.row.textContent, /仅支持 JPG/);
  t = await setup(); item = t.item('pic.jpg', 'saver'); await t.run([item]); assert.match(item.row.textContent, /TF 卡/); assert.equal(t.state.sent.length, 0);
  t = await setup(); const skipped = t.item('skip.txt'); skipped.skip = true; await t.run([skipped]);
  assert.match(skipped.row.textContent, /已移除/); assert.equal(t.state.sent.length, 0);
  t = await setup({responses: ['pending']}); const first = t.item('one.txt'), queued = t.item('two.txt');
  const running = t.run([first]); await flush(); await t.run([queued]); assert.equal(t.state.sent.length, 1);
  first.row.children.find(b => b.textContent === '取消').onclick(); await running; await flush(); await flush(); await flush();
  assert.match(first.row.textContent, /取消/); assert.equal(t.state.sent.length, 2); assert.match(queued.row.textContent, /已保存/);
  assert.equal(vm.runInContext('uniqueName("a/b..c.HEIC")', t.context), 'a_b.c.jpg');
  assert.equal(vm.runInContext('uniqueName("a/b..c.HEIC")', t.context), 'a_b.c-2.jpg');
  assert.equal(vm.runInContext('uniqueName("...")', t.context), 'image.jpg');
  // 书籍总大小。/ Book total size.
  t = await setup({routes: {'/books?page=0&q=*': {status: 200, body: {root: '/sdcard/books', root_label: 'TF 卡', items: [], total: 3, pages: 1, bytes: 2097152}}}});
  assert.match(t.nodes.get('listState').textContent, /共 3 本 · 2 MB/);
  const walk = (node, pred, out = []) => { if (node && typeof node === 'object') { if (pred(node)) out.push(node); for (const c of node.children || []) walk(c, pred, out); } return out; };
  const text = node => typeof node === 'string' ? node : (node.text || '') + (node.children || []).map(text).join('');
  // 设置：分组、各类控件与保存正文。/ Settings: groups, each control type and posted bodies.
  const settingItems = [
    {key: 'refresh', label: '刷新', group: '显示', type: 'enum', value: 1, options: [{value: 0, label: '快'}, {value: 1, label: '清晰'}]},
    {key: 'sleep', label: '休眠', group: '电源', type: 'enum', value: 5, options: [1, 2, 5, 10, 30].map(v => ({value: v, label: v + ' 分钟'}))},
    {key: 'bold', label: '加粗', group: '阅读', type: 'bool', value: false},
    {key: 'font_size', label: '字号', group: '阅读', type: 'int', value: 16, min: 12, max: 17, step: 1},
    {key: 'weather_city', label: '城市', group: '天气', type: 'text', value: '', placeholder: '例如 杭州'},
    {key: 'weather_refresh', label: '立即更新天气', group: '天气', type: 'action'}];
  let settingStatus = 200, settingReads = 0;
  t = await setup({routes: {'/settings': (url, o) => o.method === 'POST' ? {status: settingStatus, body: settingStatus === 200 ? {ok: true} : {error: '设置值无效或超出范围'}} : (++settingReads, {status: 200, body: {items: settingItems}})}});
  await vm.runInContext('loadSettings()', t.context);
  const cards = t.nodes.get('settings').children;
  assert.equal(t.nodes.get('settings').hidden, false);
  assert.deepEqual(cards.map(c => c.children[0].textContent), ['显示', '电源', '阅读', '天气']);
  walk(cards[0], n => n.textContent === '快')[0].onclick(); await flush();
  assert.deepEqual(t.state.bodies.at(-1), {url: '/settings', method: 'POST', body: {refresh: 0}, type: 'application/json'});
  assert.match(t.nodes.get('toast').textContent, /已保存/);
  const select = walk(cards[1], n => n.tag === 'select')[0]; assert.equal(select.children.length, 5);
  select.value = '10'; select.onchange(); await flush(); assert.deepEqual(t.state.bodies.at(-1).body, {sleep: 10});
  const sw = walk(cards[2], n => n.className && n.className.startsWith('sw'))[0]; sw.onclick(); await flush();
  assert.deepEqual(t.state.bodies.at(-1).body, {bold: true}); assert.equal(sw.className, 'sw on');
  const plus = walk(cards[2], n => n.textContent === '+')[0]; plus.onclick(); plus.onclick(); await t.timers();
  assert.deepEqual(t.state.bodies.at(-1).body, {font_size: 17}); assert(plus.disabled);
  const city = walk(cards[3], n => n.tag === 'input')[0]; assert.equal(city.placeholder, '例如 杭州');
  city.value = ' 杭州 '; await walk(cards[3], n => n.textContent === '保存')[0].onclick();
  assert.deepEqual(t.state.bodies.at(-1).body, {weather_city: '杭州'});
  const posted = t.state.bodies.length; city.value = '一二三四五六七八九十一二'; await walk(cards[3], n => n.textContent === '保存')[0].onclick();
  assert.equal(t.state.bodies.length, posted); assert.equal(t.nodes.get('toast').className, 'bad');
  await walk(cards[3], n => n.textContent === '执行')[0].onclick();
  assert.deepEqual(t.state.bodies.at(-1).body, {weather_refresh: true});
  settingStatus = 400; const reads = settingReads; walk(t.nodes.get('settings').children[0], n => n.textContent === '清晰')[0].onclick(); await flush(); await flush();
  assert.match(t.nodes.get('toast').textContent, /超出范围/); assert.equal(settingReads, reads + 1);
  t = await setup({routes: {'/settings': {status: 404, body: {error: '设备不支持网页设置'}}}});
  await vm.runInContext('loadSettings()', t.context); assert.equal(t.nodes.get('settings').hidden, true);
  // 复制地址在无剪贴板环境下给出失败提示。/ Copying without a clipboard reports failure.
  await t.nodes.get('copyAddr').onclick(); assert.match(t.nodes.get('toast').textContent, /复制失败/);
  // 阅读统计：数字、7 天柱、26 周热力图与 CSV。/ Reading stats: numbers, 7-day bars, 26-week heatmap and CSV.
  const days = Array.from({length: 371}, (_, i) => i % 3 ? i % 70 : 0); days[0] = 42;
  t = await setup({routes: {'/stats': {status: 200, body: {dated: true, today: 42, week: 125, month: 600, total: 6001, pages: 900, finished: 3, streak: 4, best: 9, days}}}});
  t.context.today = new Date(2026, 10, 28, 9);
  await vm.runInContext('loadStats().then(()=>renderStats(stats,today))', t.context);
  const tiles = t.nodes.get('nums').children.map(text);
  assert(tiles.includes('42 分钟今天') && tiles.includes('2 小时 5 分本周') && tiles.includes('100 小时累计') && tiles.includes('4 天连续阅读'));
  assert.equal(t.nodes.get('chartCard').hidden, false); assert.equal(t.nodes.get('csv').disabled, false);
  const week = t.nodes.get('week').children[0];
  assert.equal(walk(week, n => n.tag === 'text' && n.textContent === '今天').length, 1);
  assert.equal(walk(week, n => n.tag === 'rect').length, 7 - [6, 5, 4, 3, 2, 1, 0].filter(i => !days[i]).length);
  const cells = walk(t.nodes.get('heat').children[0], n => n.tag === 'rect');
  assert.equal(cells.length, 25 * 7 + 6); // 2026-11-28 是周六 / is a Saturday
  assert.equal(cells.at(-1).children[0].textContent, '2026-11-28 · 42 分钟'); assert.equal(cells.at(-1).attrs.fill, '#4a4a4a');
  assert.equal(walk(t.nodes.get('heat').children[0], n => n.tag === 'text' && /月$/.test(n.textContent)).length >= 5, true);
  assert.equal(vm.runInContext('statsCSV([42,0,7],today)', t.context), 'date,minutes\n2026-11-26,7\n2026-11-27,0\n2026-11-28,42\n');
  // 阅读票根海报：按钮生成图片并提供下载；竖版/横版都能在画布上画完。/ Ticket poster: the button renders and offers a download; portrait and landscape both draw.
  assert.equal(t.nodes.get('poster').disabled, false); t.nodes.get('poster').onclick();
  assert.equal(t.nodes.get('posterCard').hidden, false); assert.equal(t.nodes.get('posterImg').src, 'blob:poster'); assert.equal(t.nodes.get('posterDl').href, 'blob:poster');
  assert.match(t.nodes.get('posterDl').download, /^ajie-ticket-\d{4}-\d\d-\d\d\.png$/);
  t.nodes.get('pLand').onclick(); assert.match(t.nodes.get('posterDl').download, /-h\.png$/); assert.equal(t.nodes.get('pLand').className, 'on');
  t.state.drawn.length = 0; vm.runInContext('drawPoster(document.createElement("canvas").getContext("2d"),stats,today)', t.context);
  assert(t.state.drawn.includes('06.01') && t.state.drawn.includes('11.28') && t.state.drawn.join('').includes('No. 2026-1128-' + vm.runInContext('ticketInfo(stats,today).tail', t.context)));
  assert(!t.state.drawn.includes('时间未校准') && t.state.drawn.includes('900'));
  t = await setup({routes: {'/stats': {status: 200, body: {dated: false, today: 5, days: []}}}});
  await vm.runInContext('loadStats()', t.context);
  assert.equal(t.nodes.get('statsUndated').hidden, false); assert.equal(t.nodes.get('heatCard').hidden, true); assert(t.nodes.get('csv').disabled);
  assert.equal(t.nodes.get('poster').disabled, false); t.context.today = new Date(2026, 10, 28, 9);
  for (const land of [false, true]) {
    t.state.drawn.length = 0; vm.runInContext('drawPoster(document.createElement("canvas").getContext("2d"),stats,today,' + land + ')', t.context);
    assert(t.state.drawn.includes('时间未校准') && /No\. 0000-0000-\d{4}/.test(t.state.drawn.join('')) && !t.state.drawn.some(x => /^\d\d\.\d\d$|2026/.test(x)));
  }
  t.nodes.get('poster').onclick(); assert.equal(t.nodes.get('posterCard').hidden, false);
  t = await setup({routes: {'/stats': {status: 404, body: {error: 'x'}}}});
  await vm.runInContext('loadStats()', t.context); assert.equal(t.nodes.get('statsOff').hidden, false);
  // 倒数日：天数、增改删整表 PUT。/ Countdown: day counts and whole-list PUT on add/edit/delete.
  t = await setup({routes: {'/countdown': (url, o) => o.method === 'PUT' ? {status: 200, body: {ok: true}} : {status: 200, body: {items: [
    {name: '春节', date: '2027-02-06', lunar: false, yearly: false}, {name: '生日', date: '2000-12-01', yearly: true}, {name: '中秋', date: '2026-08-15', lunar: true, yearly: true}]}}}});
  t.context.today = new Date(2026, 10, 28, 20);
  assert.equal(vm.runInContext('countdownDays({date:"2027-02-06"},today)', t.context), 70);
  assert.equal(vm.runInContext('countdownDays({date:"2000-12-01",yearly:true},today)', t.context), 3);
  assert.equal(vm.runInContext('countdownDays({date:"2000-11-28",yearly:true},today)', t.context), 0);
  assert.equal(vm.runInContext('countdownDays({date:"2026-11-20"},today)', t.context), -8);
  assert.equal(vm.runInContext('countdownDays({date:"2024-02-29",yearly:true},new Date(2027,1,1))', t.context), 27);
  assert.equal(vm.runInContext('countdownDays({date:"2026-08-15",lunar:true},today)', t.context), null);
  await vm.runInContext('loadCountdown()', t.context);
  assert.equal(t.nodes.get('cdCard').hidden, false); assert.equal(t.nodes.get('cdList').children.length, 3);
  assert.match(text(t.nodes.get('cdList').children[2]), /农历 8 月 15 日 · 每年/);
  vm.runInContext('editCountdown(-1)', t.context); t.nodes.get('cdName').value = '考试'; t.nodes.get('cdDate').value = '2026-12-20'; t.nodes.get('cdYearly').checked = false;
  await vm.runInContext('submitCountdown()', t.context);
  assert.equal(t.state.bodies.at(-1).method, 'PUT'); assert.equal(t.state.bodies.at(-1).body.items.length, 4);
  assert.deepEqual(t.state.bodies.at(-1).body.items[3], {name: '考试', date: '2026-12-20', lunar: false, yearly: false});
  assert.equal(t.nodes.get('cdForm').hidden, true);
  vm.runInContext('editCountdown(0)', t.context); t.nodes.get('cdName').value = '一二三四五六七八九'; const puts = t.state.bodies.length;
  await vm.runInContext('submitCountdown()', t.context); assert.equal(t.state.bodies.length, puts);
  t.nodes.get('cdName').value = '过年'; t.nodes.get('cdLunar').checked = true; await vm.runInContext('submitCountdown()', t.context);
  assert.deepEqual(t.state.bodies.at(-1).body.items[0], {name: '过年', date: '2027-02-06', lunar: true, yearly: false});
  await vm.runInContext('removeCountdown(1)', t.context);
  assert.deepEqual(t.state.bodies.at(-1).body.items.map(x => x.name), ['过年', '中秋', '考试']);
  // 固件：浏览器预检、上传与重启确认。/ Firmware: browser pre-check, upload and restart confirmation.
  const image = (project, version, chip = 9) => { const b = new Uint8Array(4096); b[0] = 0xE9; b[1] = 5; b[12] = chip;
    b.set([0x32, 0x54, 0xCD, 0xAB], 32); b.set(Buffer.from(version), 48); b.set(Buffer.from(project), 80); return b; };
  const binFile = (name, bytes) => ({name, size: bytes.length, slice: (a, z) => ({arrayBuffer: async () => bytes.slice(a, z).buffer})});
  let fwRunning = '0.2.0';
  t = await setup({responses: [{status: 422, body: {error: '固件校验失败（文件不完整或已损坏），旧固件未改动'}}, {status: 200, body: {ok: true, version: '0.3.0'}}],
    routes: {'/firmware': () => ({status: 200, body: {running: {label: 'ota_0', version: fwRunning, project: 'AJie'}, next: {label: 'ota_1', size: 4194304}, rollback_enabled: true}})}});
  await vm.runInContext('loadFirmware()', t.context);
  assert.equal(t.nodes.get('fwPick').disabled, false); assert.equal(t.nodes.get('fwRollback').textContent, '已开启');
  t.context.f = binFile('ReadPico.bin', image('ReadPico', '1.0.0')); await vm.runInContext('chooseFirmware(f)', t.context);
  assert.match(t.nodes.get('fwFile').textContent, /不是 AJie 固件（项目名“ReadPico”）/); assert.equal(t.nodes.get('fwGo').hidden, true);
  t.context.f = binFile('s2.bin', image('AJie', '0.3.0', 2)); await vm.runInContext('chooseFirmware(f)', t.context);
  assert.match(t.nodes.get('fwFile').textContent, /ESP32-S3/);
  t.context.f = binFile('merged.bin', new Uint8Array(4096)); await vm.runInContext('chooseFirmware(f)', t.context);
  assert.match(t.nodes.get('fwFile').textContent, /不是 ESP 应用固件/);
  t.context.f = binFile('AJie.bin', image('AJie', '0.3.0')); await vm.runInContext('chooseFirmware(f)', t.context);
  assert.match(t.nodes.get('fwFile').textContent, /版本 0\.3\.0/); assert.equal(t.nodes.get('fwGo').hidden, false);
  await vm.runInContext('startFirmware()', t.context);
  assert.equal(t.state.sent.at(-1), '/firmware'); assert.match(t.nodes.get('fwState').textContent, /校验失败/); assert.equal(t.nodes.get('fwGo').hidden, false);
  assert.equal(vm.runInContext('busy', t.context), false);
  await vm.runInContext('startFirmware()', t.context);
  assert.match(t.nodes.get('fwState').textContent, /已写入 0\.3\.0，设备正在重启/); assert.equal(vm.runInContext('busy', t.context), true);
  await t.timers(); assert.doesNotMatch(t.nodes.get('fwState').textContent, /已运行新版本/);
  fwRunning = '0.3.0'; await t.timers(); await flush();
  assert.match(t.nodes.get('fwState').textContent, /已运行新版本 0\.3\.0/); assert.equal(vm.runInContext('busy', t.context), false);
  console.log('transfer web interaction tests passed');
})().catch(error => { console.error(error); process.exitCode = 1; });
