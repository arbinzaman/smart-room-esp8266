import { formatStatus, getLatest, setCorsHeaders } from './_store.js';

export default async function handler(req, res) {
  setCorsHeaders(res);
  if (req.method === 'OPTIONS') return res.status(204).end();
  const latest = await getLatest();
  return res.status(200).json(formatStatus(latest));
}
