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
  const action = getParam(req, 'action');

  if (action === 'mute') {
    await queueCmd({ buzzerAction: 'mute' });
    const next = await setLatest({ ...latest, alarmMuted: true, buzzerActive: false });
    return res.status(200).json(formatStatus(next));
  }

  if (action === 'test') {
    await queueCmd({ buzzerAction: 'test' });
    const next = await setLatest({ ...latest, alarmMuted: false, buzzerActive: true });
    return res.status(200).json(formatStatus(next));
  }

  return res.status(200).json(formatStatus(latest));
}
