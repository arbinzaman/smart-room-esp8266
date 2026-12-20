import {
  formatStatus,
  getLatest,
  getParam,
  queueCmd,
  setCorsHeaders,
  setLatest,
  VALID_MODES,
  VALID_PINS,
} from './_store.js';

export default async function handler(req, res) {
  setCorsHeaders(res);
  if (req.method === 'OPTIONS') return res.status(204).end();

  const latest = await getLatest();
  const pin = getParam(req, 'pin');
  const mode = getParam(req, 'mode');
  const test = getParam(req, 'test');

  const cmdPatch = {};
  const statePatch = {};

  if (pin !== undefined) {
    const upper = pin.toUpperCase();
    if (!VALID_PINS.has(upper)) {
      return res.status(400).json({ error: 'Invalid or reserved pin' });
    }
    cmdPatch.buzzerPin = upper;
    statePatch.buzzerPin = upper;
  }

  if (mode !== undefined) {
    const lower = mode.toLowerCase();
    if (!VALID_MODES.has(lower)) {
      return res.status(400).json({ error: 'Invalid buzzer mode' });
    }
    cmdPatch.buzzerMode = lower;
    statePatch.buzzerMode = lower;
  }

  if (test === '1' || test === 'true') {
    cmdPatch.buzzerAction = 'test';
    statePatch.alarmMuted = false;
    statePatch.buzzerActive = true;
  }

  if (Object.keys(cmdPatch).length > 0) {
    await queueCmd(cmdPatch);
    const next = await setLatest({ ...latest, ...statePatch });
    return res.status(200).json(formatStatus(next));
  }

  return res.status(200).json(formatStatus(latest));
}
