const { getEngine } = require('./_engine');

module.exports = (req, res) => {
  res.setHeader('Access-Control-Allow-Origin', '*');
  if (req.method === 'OPTIONS') return res.status(204).end();

  const engine = getEngine();
  res.status(200).json(engine.stats());
};
