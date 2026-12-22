// Lottup AxeOS: Bitcoin address checksum, so a typo in the payout address is
// caught before it's saved. Covers bech32 and bech32m (bc1..., tb1..., bcrt1...)
// and base58check (1..., 3..., and the testnet m..., n..., 2...).
// SHA-256 is done here because crypto.subtle only exists on HTTPS pages,
// and the miner's web interface is plain HTTP.

export type AddressCheck = 'valid' | 'invalid' | 'not-an-address';

const BECH32_CHARS = 'qpzry9x8gf2tvdw0s3jn54khce6mua7l';
const BECH32_CONST = 1;
const BECH32M_CONST = 0x2bc830a3;
const BASE58_CHARS = '123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz';
const BASE58_VERSIONS = [0x00, 0x05, 0x6f, 0xc4]; // P2PKH, P2SH, testnet P2PKH, testnet P2SH

/** The address part of a stratum user ("address.worker" or just "address"). */
export function payoutAddress(stratumUser: string): string {
  return (stratumUser || '').trim().split('.')[0];
}

/**
 * 'not-an-address' when the text doesn't look like a Bitcoin address at all
 * (an account name on a shared pool, for example), so it isn't flagged.
 */
export function checkAddress(address: string): AddressCheck {
  if (/^(bc|tb|bcrt)1/i.test(address)) return checkBech32(address) ? 'valid' : 'invalid';
  if (/^[13mn2][1-9A-HJ-NP-Za-km-z]{24,34}$/.test(address)) return checkBase58(address) ? 'valid' : 'invalid';
  return 'not-an-address';
}

function polymod(values: number[]): number {
  const gen = [0x3b6a57b2, 0x26508e6d, 0x1ea119fa, 0x3d4233dd, 0x2a1462b3];
  let chk = 1;
  for (const v of values) {
    const top = chk >>> 25;
    chk = ((chk & 0x1ffffff) << 5) ^ v;
    for (let i = 0; i < 5; i++) if ((top >>> i) & 1) chk ^= gen[i];
  }
  return chk >>> 0;
}

function checkBech32(address: string): boolean {
  if (address !== address.toLowerCase() && address !== address.toUpperCase()) return false;
  const addr = address.toLowerCase();
  const sep = addr.lastIndexOf('1');
  if (sep < 1 || sep + 7 > addr.length || addr.length > 90) return false;
  const hrp = addr.slice(0, sep);
  const data: number[] = [];
  for (const c of addr.slice(sep + 1)) {
    const v = BECH32_CHARS.indexOf(c);
    if (v < 0) return false;
    data.push(v);
  }
  const expanded = [...hrp].map(c => c.charCodeAt(0) >> 5).concat(0, [...hrp].map(c => c.charCodeAt(0) & 31));
  const constant = polymod(expanded.concat(data));
  const version = data[0];
  if (version > 16) return false;
  // Segwit v0 uses bech32, v1 and later (taproot) use bech32m
  if (constant !== (version === 0 ? BECH32_CONST : BECH32M_CONST)) return false;

  // The witness program must be 2 to 40 bytes, and 20 or 32 for v0
  const programBits = (data.length - 7) * 5;
  const programBytes = Math.floor(programBits / 8);
  if (programBits % 8 > 4 || programBytes < 2 || programBytes > 40) return false;
  return version !== 0 || programBytes === 20 || programBytes === 32;
}

function checkBase58(address: string): boolean {
  let bytes: number[] = [0];
  for (const c of address) {
    let carry = BASE58_CHARS.indexOf(c);
    if (carry < 0) return false;
    for (let i = 0; i < bytes.length; i++) {
      carry += bytes[i] * 58;
      bytes[i] = carry & 0xff;
      carry >>= 8;
    }
    while (carry) {
      bytes.push(carry & 0xff);
      carry >>= 8;
    }
  }
  for (const c of address) {
    if (c !== '1') break;
    bytes.push(0);
  }
  bytes = bytes.reverse();
  if (bytes.length !== 25 || !BASE58_VERSIONS.includes(bytes[0])) return false;
  const payload = bytes.slice(0, 21);
  const checksum = sha256(sha256(payload)).slice(0, 4);
  return checksum.every((b, i) => b === bytes[21 + i]);
}

const K = [
  0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
  0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
  0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
  0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
  0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
  0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
  0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
  0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
];

function sha256(message: number[]): number[] {
  const h = [0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19];
  const bitLength = message.length * 8;
  const padded = message.concat(0x80);
  while (padded.length % 64 !== 56) padded.push(0);
  for (let i = 7; i >= 0; i--) padded.push(i > 3 ? 0 : (bitLength >>> (i * 8)) & 0xff);

  const rotr = (x: number, n: number) => (x >>> n) | (x << (32 - n));
  const w = new Array<number>(64);
  for (let off = 0; off < padded.length; off += 64) {
    for (let i = 0; i < 16; i++) {
      w[i] = (padded[off + i * 4] << 24) | (padded[off + i * 4 + 1] << 16) | (padded[off + i * 4 + 2] << 8) | padded[off + i * 4 + 3];
    }
    for (let i = 16; i < 64; i++) {
      const s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >>> 3);
      const s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >>> 10);
      w[i] = (w[i - 16] + s0 + w[i - 7] + s1) | 0;
    }
    let [a, b, c, d, e, f, g, hh] = h;
    for (let i = 0; i < 64; i++) {
      const t1 = (hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i]) | 0;
      const t2 = ((rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c))) | 0;
      hh = g; g = f; f = e; e = (d + t1) | 0;
      d = c; c = b; b = a; a = (t1 + t2) | 0;
    }
    h[0] = (h[0] + a) | 0; h[1] = (h[1] + b) | 0; h[2] = (h[2] + c) | 0; h[3] = (h[3] + d) | 0;
    h[4] = (h[4] + e) | 0; h[5] = (h[5] + f) | 0; h[6] = (h[6] + g) | 0; h[7] = (h[7] + hh) | 0;
  }
  return h.flatMap(x => [(x >>> 24) & 0xff, (x >>> 16) & 0xff, (x >>> 8) & 0xff, x & 0xff]);
}
