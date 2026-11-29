#!/usr/bin/env node
// Home Deck — Tuya LAN discovery listener (development tool).
//
// Listens for the broadcast beacons that Tuya Wi-Fi devices send every few
// seconds and prints device ID, IP address, protocol version and product key.
// No credentials are required: beacons are either plaintext (UDP 6666,
// protocol 3.1) or encrypted with a well-known public key (UDP 6667 for
// 3.3/3.4, UDP 7000 for 3.5).
//
// Usage: node tools/tuya-discovery/discover.js [seconds] [--json]

'use strict';

const dgram = require('dgram');
const crypto = require('crypto');

const args = process.argv.slice(2);
const seconds = Number(args.find((a) => /^\d+$/.test(a)) || 20);
const asJson = args.includes('--json');

// Public key used by Tuya firmware to obfuscate discovery broadcasts.
const UDP_KEY = crypto.createHash('md5').update('yGAdlopoPVldABfn').digest();

const devices = new Map();

function decode55AA(msg) {
  if (msg.length < 28 || msg.readUInt32BE(0) !== 0x000055aa) return null;
  const len = msg.readUInt32BE(12);
  const end = 16 + len;
  if (end > msg.length) return null;
  // Device-originated frames carry a 4-byte return code before the payload.
  let start = 16;
  if ((msg.readUInt32BE(16) & 0xffffff00) === 0) start = 20;
  const payload = msg.subarray(start, end - 8);
  if (payload[0] === 0x7b /* '{' */) return JSON.parse(payload.toString('utf8'));
  const d = crypto.createDecipheriv('aes-128-ecb', UDP_KEY, null);
  const plain = Buffer.concat([d.update(payload), d.final()]);
  return JSON.parse(plain.toString('utf8'));
}

function decode6699(msg) {
  if (msg.length < 50 || msg.readUInt32BE(0) !== 0x00006699) return null;
  const len = msg.readUInt32BE(14);
  const header = msg.subarray(4, 18);
  const body = msg.subarray(18, 18 + len);
  const iv = body.subarray(0, 12);
  const tag = body.subarray(body.length - 16);
  const ct = body.subarray(12, body.length - 16);
  const d = crypto.createDecipheriv('aes-128-gcm', UDP_KEY, iv);
  d.setAAD(header);
  d.setAuthTag(tag);
  let plain = Buffer.concat([d.update(ct), d.final()]);
  // 3.5 payloads are prefixed with a 4-byte return code.
  if (plain[0] !== 0x7b) plain = plain.subarray(4);
  return JSON.parse(plain.toString('utf8'));
}

function handle(port, msg, rinfo) {
  let info = null;
  try {
    info = port === 7000 ? decode6699(msg) : decode55AA(msg);
  } catch (e) {
    if (!asJson) console.error(`[${port}] undecodable beacon from ${rinfo.address}: ${e.message}`);
    return;
  }
  if (!info || !info.gwId) return;
  const prev = devices.get(info.gwId);
  const entry = {
    id: info.gwId,
    ip: info.ip || rinfo.address,
    version: info.version,
    productKey: info.productKey,
    port,
    encrypt: info.encrypt,
    lastSeen: new Date().toISOString(),
  };
  devices.set(info.gwId, entry);
  if (!prev && !asJson) {
    console.log(
      `${entry.id.padEnd(24)} ${entry.ip.padEnd(15)} v${String(entry.version).padEnd(4)} ` +
        `udp/${port} productKey=${entry.productKey}`,
    );
  }
}

for (const port of [6666, 6667, 7000]) {
  const sock = dgram.createSocket({ type: 'udp4', reuseAddr: true });
  sock.on('message', (msg, rinfo) => handle(port, msg, rinfo));
  sock.on('error', (err) => console.error(`udp/${port}: ${err.message}`));
  sock.bind(port);
}

if (!asJson) console.log(`Listening for Tuya beacons for ${seconds}s on UDP 6666/6667/7000...`);
setTimeout(() => {
  if (asJson) {
    console.log(JSON.stringify([...devices.values()], null, 2));
  } else {
    console.log(`\n${devices.size} device(s) found.`);
  }
  process.exit(0);
}, seconds * 1000);
