const { getEngineWithDelta } = require('./_engine');

const COOKIE_NAME = 'se_delta';

function parseCookies(cookieHeader) {
  const map = {};
  if (!cookieHeader) return map;
  for (const part of cookieHeader.split(';')) {
    const idx = part.indexOf('=');
    if (idx === -1) continue;
    const k = part.slice(0, idx).trim();
    const v = part.slice(idx + 1).trim();
    map[k] = v;
  }
  return map;
}

function readDelta(req) {
  try {
    const cookies = parseCookies(req.headers?.cookie);
    const raw = cookies[COOKIE_NAME];
    if (!raw) return { added: [], deleted: [] };
    const decoded = JSON.parse(Buffer.from(raw, 'base64url').toString('utf8'));
    return {
      added: Array.isArray(decoded.added) ? decoded.added : [],
      deleted: Array.isArray(decoded.deleted) ? decoded.deleted : []
    };
  } catch (_) {
    return { added: [], deleted: [] };
  }
}

function writeDeltaCookie(res, delta) {
  const payload = {
    added: delta.added || [],
    deleted: delta.deleted || []
  };
  let encoded = Buffer.from(JSON.stringify(payload), 'utf8').toString('base64url');
  // Keep cookie safely under 3.5 KB browser limit
  while (encoded.length > 3500 && payload.added.length > 1) {
    payload.added.shift();
    encoded = Buffer.from(JSON.stringify(payload), 'utf8').toString('base64url');
  }
  res.setHeader('Set-Cookie', `${COOKIE_NAME}=${encoded}; Path=/; Max-Age=86400; SameSite=Lax`);
}

function getRoute(req) {
  if (req.query && typeof req.query.route === 'string' && req.query.route) {
    return req.query.route;
  }
  const urlPath = (req.url || '').split('?')[0];
  return urlPath.replace(/^\/api\/?/, '').replace(/\/+$/, '');
}

function parseBody(req) {
  if (!req.body) return {};
  if (typeof req.body === 'string') {
    try { return JSON.parse(req.body); } catch (_) { return {}; }
  }
  return req.body;
}

module.exports = (req, res) => {
  res.setHeader('Access-Control-Allow-Origin', '*');
  res.setHeader('Access-Control-Allow-Methods', 'GET, POST, OPTIONS');
  res.setHeader('Access-Control-Allow-Headers', 'Content-Type');
  res.setHeader('Cache-Control', 'no-store, no-cache, must-revalidate');

  if (req.method === 'OPTIONS') {
    return res.status(204).end();
  }

  const route = getRoute(req);
  const delta = readDelta(req);

  if (route === 'stats') {
    const engine = getEngineWithDelta(delta);
    return res.status(200).json(engine.stats());
  }

  if (route === 'autocomplete') {
    const prefix = typeof req.query?.prefix === 'string' ? req.query.prefix : '';
    const limitRaw = parseInt(req.query?.limit, 10);
    const limit = Number.isFinite(limitRaw) && limitRaw >= 1 && limitRaw <= 20 ? limitRaw : 5;

    const engine = getEngineWithDelta(delta);
    const suggestions = engine.autocomplete(prefix, limit);
    return res.status(200).json({ prefix, suggestions });
  }

  if (route === 'search') {
    const q = typeof req.query?.q === 'string' ? req.query.q : '';
    const kRaw = parseInt(req.query?.k, 10);
    const k = Number.isFinite(kRaw) && kRaw >= 1 && kRaw <= 50 ? kRaw : 10;

    const engine = getEngineWithDelta(delta);
    const t0 = process.hrtime.bigint();
    const results = q.trim() ? engine.search(q, k) : [];
    const t1 = process.hrtime.bigint();
    const latencyMs = Number(t1 - t0) / 1e6;

    return res.status(200).json({
      query: q,
      k,
      latency_ms: Number(latencyMs.toFixed(4)),
      total_hits: results.length,
      results
    });
  }

  if (route === 'documents') {
    if (req.method !== 'POST') {
      return res.status(405).json({ error: 'Method Not Allowed' });
    }
    const body = parseBody(req);
    const docPath = String(body.path || '').trim();
    const content = String(body.content || '');
    if (!docPath || !content.trim()) {
      return res.status(400).json({ error: 'Both path and content are required' });
    }

    delta.added.push({
      path: docPath,
      content,
      timestamp: Math.floor(Date.now() / 1000)
    });
    writeDeltaCookie(res, delta);

    const engine = getEngineWithDelta(delta);
    const stats = engine.stats();
    const addedId = engine.nextId - 1;

    return res.status(200).json({
      ok: true,
      doc_id: addedId,
      path: docPath,
      total_documents: stats.total_documents
    });
  }

  if (route === 'delete') {
    if (req.method !== 'POST') {
      return res.status(405).json({ error: 'Method Not Allowed' });
    }
    const body = parseBody(req);
    const rawId = req.query?.doc_id ?? body.doc_id;
    const docId = parseInt(rawId, 10);
    if (!Number.isFinite(docId)) {
      return res.status(400).json({ error: 'doc_id required' });
    }

    if (!delta.deleted.includes(docId)) {
      delta.deleted.push(docId);
    }
    writeDeltaCookie(res, delta);

    const engine = getEngineWithDelta(delta);
    const stats = engine.stats();

    return res.status(200).json({
      ok: true,
      doc_id: docId,
      total_documents: stats.total_documents,
      deleted_documents: stats.deleted_documents
    });
  }

  return res.status(404).json({ error: 'Not Found' });
};
