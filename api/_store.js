import { getCache } from '@vercel/functions';

const DEFAULT_STATE = {
  temperature: null,
  humidity: null,
  gasLevel: 0,
  gasAlert: false,
  distanceCm: -1,
  securityArmed: false,
  intruderAlert: false,
  buzzerActive: false,
  wifiRssi: 0,
  uptime: 0,
  gasThreshold: 450,
  distThreshold: 80,
  alarmMuted: false,
  dhtPin: 'None',
  dhtType: 'DHT11',
  buzzerPin: 'D1',
  buzzerMode: 'tone',
  localIp: '',
  lastSeenMs: 0,
};

const VALID_PINS = new Set(['D0', 'D1', 'D2', 'D3', 'D4', 'D7', 'D8']);
const VALID_MODES = new Set(['tone', 'high', 'low']);

function memStore() {
  if (!globalThis.__srMem) {
    globalThis.__srMem = { latest: null, cmd: null };
  }
  return globalThis.__srMem;
}

function getRuntimeCache() {
  try {
    return getCache({ namespace: 'smartroom-arbin-v1' });
  } catch {
    return null;
  }
}

export function setCorsHeaders(res) {
  res.setHeader('Cache-Control', 'no-store, max-age=0');
  res.setHeader('Access-Control-Allow-Origin', '*');
  res.setHeader('Access-Control-Allow-Methods', 'GET, POST, OPTIONS');
  res.setHeader('Access-Control-Allow-Headers', 'Content-Type');
}

export async function getLatest() {
  const cache = getRuntimeCache();
  if (cache) {
    try {
      const val = await cache.get('latest');
      if (val && typeof val === 'object') {
        memStore().latest = val;
        return { ...DEFAULT_STATE, ...val };
      }
    } catch {
      // fall through to memory fallback
    }
  }
  const mem = memStore().latest;
  return mem ? { ...DEFAULT_STATE, ...mem } : { ...DEFAULT_STATE };
}

export async function setLatest(state) {
  const merged = { ...DEFAULT_STATE, ...state };
  memStore().latest = merged;
  const cache = getRuntimeCache();
  if (cache) {
    try {
      await cache.set('latest', merged, { ttl: 3600, tags: ['smartroom'] });
    } catch {
      // keep memory fallback
    }
  }
  return merged;
}

export async function getPendingCmd() {
  const cache = getRuntimeCache();
  if (cache) {
    try {
      const val = await cache.get('cmd');
      if (val && typeof val === 'object') {
        memStore().cmd = val;
        return val;
      }
    } catch {
      // fall through
    }
  }
  return memStore().cmd || null;
}

export async function queueCmd(patch) {
  const existing = (await getPendingCmd()) || {};
  const next = { ...existing, ...patch };
  memStore().cmd = next;
  const cache = getRuntimeCache();
  if (cache) {
    try {
      await cache.set('cmd', next, { ttl: 120, tags: ['smartroom-cmd'] });
    } catch {
      // keep memory fallback
    }
  }
  return next;
}

export async function clearPendingCmd() {
  memStore().cmd = null;
  const cache = getRuntimeCache();
  if (cache) {
    try {
      await cache.delete('cmd');
    } catch {
      // ignore
    }
  }
}

export function formatStatus(latest) {
  const lastSeenMs = Number(latest.lastSeenMs) || 0;
  const ageMs = lastSeenMs ? Math.max(0, Date.now() - lastSeenMs) : -1;
  const online = lastSeenMs > 0 && ageMs < 15000;
  const lastSeenSec = lastSeenMs > 0 ? Math.floor(ageMs / 1000) : -1;
  return {
    ...DEFAULT_STATE,
    ...latest,
    online,
    lastSeenSec,
    source: 'cloud',
  };
}

export function getParam(req, name) {
  if (req.query && req.query[name] !== undefined) {
    return String(req.query[name]);
  }
  try {
    const url = new URL(req.url, 'http://localhost');
    const v = url.searchParams.get(name);
    if (v !== null) return v;
  } catch {
    // ignore
  }
  if (req.body && typeof req.body === 'object' && req.body[name] !== undefined) {
    return String(req.body[name]);
  }
  return undefined;
}

export async function parseJsonBody(req) {
  if (req.body && typeof req.body === 'object') {
    return req.body;
  }
  if (typeof req.body === 'string' && req.body.trim()) {
    return JSON.parse(req.body);
  }
  const chunks = [];
  for await (const chunk of req) {
    chunks.push(typeof chunk === 'string' ? Buffer.from(chunk) : chunk);
  }
  const raw = Buffer.concat(chunks).toString('utf8').trim();
  return raw ? JSON.parse(raw) : {};
}

export { VALID_PINS, VALID_MODES };
