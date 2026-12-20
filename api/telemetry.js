import {
  clearPendingCmd,
  getLatest,
  getPendingCmd,
  parseJsonBody,
  setCorsHeaders,
  setLatest,
} from './_store.js';

export default async function handler(req, res) {
  setCorsHeaders(res);
  if (req.method === 'OPTIONS') return res.status(204).end();
  if (req.method !== 'POST') {
    return res.status(405).json({ error: 'Method not allowed. Use POST.' });
  }

  let body;
  try {
    body = await parseJsonBody(req);
  } catch {
    return res.status(400).json({ error: 'Invalid JSON body' });
  }

  const current = await getLatest();
  const cmd = await getPendingCmd();

  const patch = {
    temperature: body.temperature === null || body.temperature === undefined ? null : Number(body.temperature),
    humidity: body.humidity === null || body.humidity === undefined ? null : Number(body.humidity),
    gasLevel: body.gasLevel !== undefined ? Number(body.gasLevel) : current.gasLevel,
    gasAlert: body.gasAlert !== undefined ? Boolean(body.gasAlert) : current.gasAlert,
    distanceCm: body.distanceCm !== undefined ? Number(body.distanceCm) : current.distanceCm,
    securityArmed: body.securityArmed !== undefined ? Boolean(body.securityArmed) : current.securityArmed,
    intruderAlert: body.intruderAlert !== undefined ? Boolean(body.intruderAlert) : current.intruderAlert,
    buzzerActive: body.buzzerActive !== undefined ? Boolean(body.buzzerActive) : current.buzzerActive,
    wifiRssi: body.wifiRssi !== undefined ? Number(body.wifiRssi) : current.wifiRssi,
    uptime: body.uptime !== undefined ? Number(body.uptime) : current.uptime,
    gasThreshold: body.gasThreshold !== undefined ? Number(body.gasThreshold) : current.gasThreshold,
    distThreshold: body.distThreshold !== undefined ? Number(body.distThreshold) : current.distThreshold,
    alarmMuted: body.alarmMuted !== undefined ? Boolean(body.alarmMuted) : current.alarmMuted,
    dhtPin: body.dhtPin !== undefined ? String(body.dhtPin) : current.dhtPin,
    dhtType: body.dhtType !== undefined ? String(body.dhtType) : current.dhtType,
    buzzerPin: body.buzzerPin !== undefined ? String(body.buzzerPin) : current.buzzerPin,
    buzzerMode: body.buzzerMode !== undefined ? String(body.buzzerMode) : current.buzzerMode,
    localIp: body.localIp !== undefined ? String(body.localIp) : current.localIp,
    lastSeenMs: Date.now(),
  };

  await setLatest({ ...current, ...patch });

  if (cmd) {
    await clearPendingCmd();
  }

  return res.status(200).json({ ok: true, cmd: cmd || null });
}
