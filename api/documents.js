const { getEngine } = require('./_engine');

module.exports = (req, res) => {
  res.setHeader('Access-Control-Allow-Origin', '*');
  res.setHeader('Access-Control-Allow-Methods', 'POST, OPTIONS');
  res.setHeader('Access-Control-Allow-Headers', 'Content-Type');
  if (req.method === 'OPTIONS') return res.status(204).end();
  if (req.method !== 'POST') return res.status(405).json({ error: 'Method Not Allowed' });

  const body = typeof req.body === 'string' ? JSON.parse(req.body || '{}') : (req.body || {});
  const docPath = String(body.path || '').trim();
  const content = String(body.content || '');
  if (!docPath || !content.trim()) {
    return res.status(400).json({ error: 'Both path and content are required' });
  }

  const engine = getEngine();
  const docId = engine.ingestDocument(docPath, content);
  const stats = engine.stats();

  res.status(200).json({
    ok: true,
    doc_id: docId,
    path: docPath,
    total_documents: stats.total_documents
  });
};
