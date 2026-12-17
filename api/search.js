const { getEngine } = require('./_engine');

module.exports = (req, res) => {
  res.setHeader('Access-Control-Allow-Origin', '*');
  if (req.method === 'OPTIONS') return res.status(204).end();

  const q = typeof req.query?.q === 'string' ? req.query.q : '';
  const kRaw = parseInt(req.query?.k, 10);
  const k = Number.isFinite(kRaw) && kRaw >= 1 && kRaw <= 50 ? kRaw : 10;

  const engine = getEngine();
  const t0 = process.hrtime.bigint();
  const results = q.trim() ? engine.search(q, k) : [];
  const t1 = process.hrtime.bigint();
  const latencyMs = Number(t1 - t0) / 1e6;

  res.status(200).json({
    query: q,
    k,
    latency_ms: Number(latencyMs.toFixed(4)),
    total_hits: results.length,
    results
  });
};
