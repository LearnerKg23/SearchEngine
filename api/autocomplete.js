const { getEngine } = require('./_engine');

module.exports = (req, res) => {
  res.setHeader('Access-Control-Allow-Origin', '*');
  if (req.method === 'OPTIONS') return res.status(204).end();

  const prefix = typeof req.query?.prefix === 'string' ? req.query.prefix : '';
  const limitRaw = parseInt(req.query?.limit, 10);
  const limit = Number.isFinite(limitRaw) && limitRaw >= 1 && limitRaw <= 20 ? limitRaw : 5;

  const engine = getEngine();
  const suggestions = engine.autocomplete(prefix, limit);

  res.status(200).json({
    prefix,
    suggestions
  });
};
