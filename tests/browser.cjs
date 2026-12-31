// Run against the extracted deployment bundle. The HuxerUI surface is a canvas.
const {chromium} = require('playwright');
const assert = require('node:assert/strict');
const {createServer} = require('node:http');
const {readFile} = require('node:fs/promises');
const {join, extname} = require('node:path');
const {once} = require('node:events');

const [, , previous, candidate] = process.argv;
let deployed = previous;
const mime = {'.html': 'text/html', '.wasm': 'application/wasm', '.js': 'text/javascript',
              '.png': 'image/png', '.svg': 'image/svg+xml'};
const requests = [];
let redirect = false;
const server = createServer(async (req, res) => {
  if (req.url === '/mcp' || req.url === '/blocked') {
    let body = '';
    for await (const part of req) body += part;
    const rpc = JSON.parse(body);
    requests.push([req.url, rpc.method, req.headers['mcp-method']]);
    if (redirect && req.url === '/mcp') {
      res.writeHead(307, {Location: '/blocked'}).end();
      return;
    }
    res.writeHead(200, {'Content-Type': 'application/json'}).end(JSON.stringify({
      jsonrpc: '2.0', id: rpc.id, result: {resultType: 'complete',
        tools: [{name: 'sample', inputSchema: {type: 'object'}}]}
    }));
    return;
  }
  if (!/^\/ariamist[.a-z-]+$/.test(req.url)) return res.writeHead(404).end();
  try {
    const data = await readFile(join(deployed, req.url.slice(1)));
    res.writeHead(200, {'Content-Type': mime[extname(req.url)] || 'application/octet-stream',
                        'Cache-Control': 'no-store'}).end(data);
  } catch {
    res.writeHead(404).end();
  }
});

async function check(browser) {
  const context = await browser.newContext({viewport: {width: 1080, height: 760}, locale: 'en-US'});
  const page = await context.newPage();
  const url = 'http://127.0.0.1:' + server.address().port + '/ariamist.html';
  const errors = [];
  page.on('pageerror', e => errors.push(e.message));
  const click = async (x, y) => {
    await page.mouse.click(x, y);
    await page.waitForTimeout(280);
  };
  const mount = async () => {
    await page.locator('canvas').waitFor({state: 'visible'});
    await page.waitForTimeout(800);
  };
  const persisted = [];
  const send = async text => {
    await click(390, 656);
    await page.keyboard.type(text);
    await click(1014, 709);
    await page.waitForFunction(async expected => {
      const open = indexedDB.open('/huxerui/org.ariamist.app');
      const db = await new Promise((resolve, reject) => {
        open.onsuccess = () => resolve(open.result);
        open.onerror = () => reject(open.error);
      });
      try {
        if (!db.objectStoreNames.contains('FILE_DATA')) return false;
        const read = db.transaction('FILE_DATA').objectStore('FILE_DATA').getAll();
        const files = await new Promise((resolve, reject) => {
          read.onsuccess = () => resolve(read.result);
          read.onerror = () => reject(read.error);
        });
        return files.some(file => {
          const data = new TextDecoder().decode(file.contents);
          return expected.every(message => data.includes('Echo: ' + message)) && !data.includes('unsavedquota');
        });
      } finally {
        db.close();
      }
    }, [...persisted, text], {timeout: 12000});
    persisted.push(text);
  };
  const deploy = async directory => {
    deployed = directory;
    // Chromium can evict a large Wasm response from the inspector cache before
    // mounting completes. Compare the bytes passed through on this navigation.
    let actual;
    await page.route('**/ariamist.wasm', async route => {
      const response = await route.fetch();
      actual = await response.body();
      await route.fulfill({response, body: actual});
    }, {times: 1});
    await page.reload();
    await mount();
    assert(actual?.equals(await readFile(join(directory, 'ariamist.wasm'))), 'Unexpected deployed Wasm');
  };
  await page.goto(url);
  await mount();
  await send('webfirst');
  const second = await context.newPage();
  await second.goto(url);
  await second.getByText(/Close the other Ariamist tab/).waitFor();
  await second.close();
  if (candidate) {
    const old = await readFile(join(previous, 'ariamist.wasm'));
    assert(!old.equals(await readFile(join(candidate, 'ariamist.wasm'))), 'Expected different Web builds');
  }
  await deploy(candidate || previous);
  assert(await page.locator('#huxerui-root').evaluate(root => {
    const transparent = element => getComputedStyle(element).backgroundColor === 'rgba(0, 0, 0, 0)';
    if (!transparent(document.documentElement) || !transparent(document.body)) return false;
    const {clientWidth: w, clientHeight: h} = root;
    const inside = (x, y) => root.contains(document.elementFromPoint(x, y));
    return inside(w / 2, h / 2) && !inside(1, 1) && !inside(w - 2, 1) &&
      !inside(1, h - 2) && !inside(w - 2, h - 2);
  }), 'Expected all four workspace corners to be transparent and outside the hit area');
  await page.evaluate(() => document.documentElement.requestFullscreen());
  assert.equal(await page.locator('#huxerui-root').evaluate(root => getComputedStyle(root).clipPath), 'none');
  await page.evaluate(() => document.exitFullscreen());
  await page.waitForFunction(() => getComputedStyle(document.querySelector('#huxerui-root')).clipPath !== 'none');
  await click(227, 124);
  await send('websecond');
  if (candidate) {
    await deploy(previous);
    await send('rollback');
    await deploy(candidate);
    await send('redeployed');
    console.log('Same-origin upgrade, rollback and redeployment retained all Echo replies');
  }
  // Create a nested project in the candidate and verify its membership survives a reload.
  await click(205, 62);
  await click(256, 133);
  await page.keyboard.type('WebGroup');
  await click(662, 425);
  await click(227, 91);
  await click(263, 166);
  await page.keyboard.type('WebProject');
  await click(660, 425);
  await click(227, 120);
  await click(266, 160);
  await send('projectchat');
  await page.reload();
  await mount();
  await page.waitForFunction(async () => {
    const open = indexedDB.open('/huxerui/org.ariamist.app');
    const db = await new Promise((resolve, reject) => {
      open.onsuccess = () => resolve(open.result);
      open.onerror = () => reject(open.error);
    });
    try {
      const read = db.transaction('FILE_DATA').objectStore('FILE_DATA').getAll();
      const files = await new Promise((resolve, reject) => {
        read.onsuccess = () => resolve(read.result);
        read.onerror = () => reject(read.error);
      });
      return files.some(file => {
        const data = new TextDecoder().decode(file.contents);
        // ProjectTree is a JSON string inside the browser profile's CBOR settings.
        const encoded = data.match(/\{"chats":\{.*?\}\],"rules":""\}/)?.[0];
        if (!encoded) return false;
        const tree = JSON.parse(encoded);
        const group = tree.nodes.find(node => node.group && node.name === 'WebGroup');
        const project = tree.nodes.find(node => !node.group && node.name === 'WebProject');
        return group && project && project.parent === group.id && !project.roots.length &&
               Object.values(tree.chats).some(chat => chat.project === project.id && !chat.current) &&
               data.includes('Echo: projectchat');
      });
    } finally {
      db.close();
    }
  }, null, {timeout: 8000});

  // Let Chromium's cached write allowance expire after reducing the origin quota.
  // Observe the browser's own abort event without simulating a storage error.
  const cdp = await context.newCDPSession(page);
  const origin = new URL(url).origin;
  await cdp.send('Storage.overrideQuotaForOrigin', {origin, quotaSize: 1});
  const quota = await cdp.send('Storage.getUsageAndQuota', {origin});
  assert(quota.overrideActive && quota.usage > quota.quota);
  await page.evaluate(() => {
    const transaction = IDBDatabase.prototype.transaction;
    IDBDatabase.prototype.transaction = function (...args) {
      const tx = transaction.apply(this, args);
      if (this.name === '/huxerui/org.ariamist.app' && tx.mode === 'readwrite') {
        tx.addEventListener('abort', () => { window.writeFailure = tx.error?.name; });
      }
      return tx;
    };
  });
  await page.waitForTimeout(35000);
  await click(390, 656);
  await page.keyboard.type('unsavedquota');
  await click(1014, 709);
  await page.waitForFunction(() => window.writeFailure, null, {timeout: 6000});
  assert.equal(await page.evaluate(() => window.writeFailure), 'QuotaExceededError');
  await cdp.send('Storage.overrideQuotaForOrigin', {origin});
  await page.reload();
  await mount();
  await send('recovered');

  // Verify tool discovery sends the required headers and a 307 never forwards the body.
  await click(306, 714);
  await click(350, 675);
  await click(490, 378);
  await page.keyboard.type(new URL('/mcp', url).href);
  await page.waitForTimeout(250);
  const probe = async y => {
    const request = page.waitForRequest(r => r.url().endsWith('/mcp'), {timeout: 8000});
    await click(710, y);
    await request;
    await page.waitForTimeout(450);
  };
  await probe(522);
  redirect = true;
  await probe(568);
  assert.deepEqual(requests, Array(2).fill(['/mcp', 'tools/list', 'tools/list']));
  assert.deepEqual(errors, []);
  await context.close();

  const denied = await browser.newPage({locale: 'en-US'});
  await denied.addInitScript(() => {
    indexedDB.open = () => { throw new DOMException('Storage unavailable', 'QuotaExceededError'); };
  });
  await denied.goto(url);
  await denied.getByText(/Could not start.*storage/).waitFor();
  console.log('Chromium ' + browser.version() + ' passed Echo, project tree, reload, tab lock, MCP, redirect, storage denial and quota recovery');
}

(async () => {
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  let browser;
  try {
    browser = await chromium.launch({args: ['--enable-unsafe-swiftshader']});
    await check(browser);
  } finally {
    if (browser) await browser.close();
    server.close();
  }
})().catch(e => { console.error(e); process.exitCode = 1; });
