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
  const armedParam = getParam(req, 'armed');

  if (armedParam === '1' || armedParam === 'true') {
    await queueCmd({ armed: true });
    const next = await setLatest({
      ...latest,
      securityArmed: true,
      intruderAlert: false,
      alarmMuted: false,
    });
    return res.status(200).json(formatStatus(next));
  }

  if (armedParam === '0' || armedParam === 'false') {
    await queueCmd({ armed: false });
    const next = await setLatest({
      ...latest,
      securityArmed: false,
      intruderAlert: false,
      alarmMuted: false,
    });
    return res.status(200).json(formatStatus(next));
  }

  return res.status(200).json(formatStatus(latest));
}
