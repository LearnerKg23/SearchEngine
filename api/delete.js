const { getEngine } = require('./_engine');

module.exports = (req, res) => {
  res.setHeader('Access-Control-Allow-Origin', '*');
  res.setHeader('Access-Control-Allow-Methods', 'POST, OPTIONS');
  res.setHeader('Access-Control-Allow-Headers', 'Content-Type');
  if (req.method === 'OPTIONS') return res.status(204).end();
  if (req.method !== 'POST') return res.status(405).json({ error: 'Method Not Allowed' });

  const rawId = req.query?.doc_id ?? req.body?.doc_id;
  const docId = parseInt(rawId, 10);
  if (!Number.isFinite(docId)) {
    return res.status(400).json({ error: 'doc_id required' });
  }

  const engine = getEngine();
  engine.deleteDocument(docId);
  const stats = engine.stats();

  res.status(200).json({
    ok: true,
    doc_id: docId,
    total_documents: stats.total_documents,
    deleted_documents: stats.deleted_documents
  });
};
