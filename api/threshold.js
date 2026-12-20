import {
  formatStatus,
  getLatest,
  getParam,
  queueCmd,
  setCorsHeaders,
  setLatest,
} from './_store.js';

export default async function handler(req, res) {
  setCorsHeaders(res);
  if (req.method === 'OPTIONS') return res.status(204).end();

  const latest = await getLatest();
  const gasParam = getParam(req, 'gas');
  const distParam = getParam(req, 'dist');
  const cmdPatch = {};
  const statePatch = {};

  if (gasParam !== undefined && !Number.isNaN(Number(gasParam))) {
    const g = Math.max(50, Math.min(1000, Math.round(Number(gasParam))));
    cmdPatch.gasThreshold = g;
    statePatch.gasThreshold = g;
    statePatch.gasAlert = Number(latest.gasLevel) >= g;
  }

  if (distParam !== undefined && !Number.isNaN(Number(distParam))) {
    const d = Math.max(5, Math.min(400, Math.round(Number(distParam))));
    cmdPatch.distThreshold = d;
    statePatch.distThreshold = d;
  }

  if (Object.keys(cmdPatch).length > 0) {
    await queueCmd(cmdPatch);
    const next = await setLatest({ ...latest, ...statePatch });
    return res.status(200).json(formatStatus(next));
  }

  return res.status(200).json(formatStatus(latest));
}
