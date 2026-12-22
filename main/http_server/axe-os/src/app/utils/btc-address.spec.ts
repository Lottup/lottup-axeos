import { checkAddress, payoutAddress } from './btc-address';

describe('btc-address', () => {
  it('accepts valid addresses', () => {
    for (const a of [
      '1A1zP1eP5QGefi2DMPTfTL5SLmv7DivfNa',
      '3J98t1WpEZ73CNmQviecrnyiWrnqRhWNLy',
      'bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t4',
      'BC1QW508D6QEJXTDG4Y5R3ZARVARY0C5XW7KV8F3T4',
      'bc1qrp33g0q5c5txsp9arysrx4k6zdkfs4nce4xj0gdcccefvpysxf3qccfmv3',
      'bc1p0xlxvlhemja6c4dqv22uapctqupfhlxm9h8z3k2e72q4k9hcz7vqzk5jj0',
      'tb1qw508d6qejxtdg4y5r3zarvary0c5xw7kxpjzsx',
    ]) expect(checkAddress(a)).withContext(a).toBe('valid');
  });

  it('catches a typo', () => {
    for (const a of [
      '1A1zP1eP5QGefi2DMPTfTL5SLmv7DivfNb',
      '3J98t1WpEZ73CNmQviecrnyiWrnqRhWNLz',
      'bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t5',
      'bc1p0xlxvlhemja6c4dqv22uapctqupfhlxm9h8z3k2e72q4k9hcz7vqzk5jj1',
    ]) expect(checkAddress(a)).withContext(a).toBe('invalid');
  });

  it('leaves pool account names alone', () => {
    expect(checkAddress('lottup')).toBe('not-an-address');
    expect(checkAddress('')).toBe('not-an-address');
  });

  it('takes the address from address.worker', () => {
    expect(payoutAddress(' bc1qabc.worker1 ')).toBe('bc1qabc');
    expect(payoutAddress('account')).toBe('account');
  });
});
