import { ComponentFixture, TestBed } from '@angular/core/testing';
import { FormsModule } from '@angular/forms';
import { provideHttpClient } from '@angular/common/http';
import { HttpTestingController, provideHttpClientTesting } from '@angular/common/http/testing';
import { provideToastr } from 'ngx-toastr';

import { SwarmCopyComponent } from './swarm-copy.component';

describe('SwarmCopyComponent', () => {
  // The example address from BIP 173
  const ADDRESS = 'bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t4';
  let fixture: ComponentFixture<SwarmCopyComponent>;
  let c: SwarmCopyComponent;
  let http: HttpTestingController;
  let question: string;

  const backup = () => ({
    settings: {
      pools: [{ id: 0, stratumURL: 'public-pool.io', stratumPort: 3333, stratumUser: `${ADDRESS}.gamma`, stratumPassword: 'x' }],
      primaryPoolIndex: 0, secondaryPoolIndex: 1, useFallbackStratum: 1, frequency: 625, coreVoltage: 1150,
    },
    lottup: {
      alerts: { ntfyUrl: 'https://ntfy.sh/x' }, electricity: { price: 0.2, cheapPrice: 0.1, currency: '€' },
      schedule: { enabled: true, cheapStart: 1320, cheapEnd: 480, cheapFrequency: 700, cheapVoltage: 1200, timezone: 'UTC0' },
    },
  });
  const settle = () => new Promise(resolve => setTimeout(resolve));
  const answer = async (url: string, body: any, options?: any) => {
    const req = http.expectOne(url);
    req.flush(body, options);
    await settle();
    return req.request;
  };

  beforeEach(() => {
    TestBed.configureTestingModule({
      declarations: [SwarmCopyComponent],
      imports: [FormsModule],
      providers: [provideHttpClient(), provideHttpClientTesting(), provideToastr()],
    });
    http = TestBed.inject(HttpTestingController);
    fixture = TestBed.createComponent(SwarmCopyComponent);
    c = fixture.componentInstance;
    c.miners = [
      { connectionAddress: '10.0.0.1', displayName: 'gamma', macAddr: 'AA' },
      { connectionAddress: '10.0.0.2', displayName: 'nerd', macAddr: 'BB' },
    ];
    http.expectOne('/api/system/info').flush({ macAddr: 'AA' });
    spyOn(window, 'confirm').and.callFake(q => { question = q ?? ''; return true; });
  });

  it('never offers to copy to this miner', () => {
    expect(c.others.map(m => m.displayName)).toEqual(['nerd']);
  });

  it('copies the tariff and alerts, but nothing about frequency or voltage', async () => {
    const done = c.copy();
    await answer('/api/lottup/backup', backup());
    const req = await answer('http://10.0.0.2/api/lottup/settings', '{}');
    await done;
    expect(req.method).toBe('POST');
    expect(req.body).toEqual({
      alerts: { ntfyUrl: 'https://ntfy.sh/x' }, electricity: { price: 0.2, cheapPrice: 0.1, currency: '€' },
      schedule: { cheapStart: 1320, cheapEnd: 480, timezone: 'UTC0' },
    });
    expect(c.results).toEqual([{ name: 'nerd', state: 'done', messages: [] }]);
  });

  it("copies the pools with the miner's own worker name, and drops its old backup pool", async () => {
    c.pools = true; c.tariff = false; c.alerts = false;
    const done = c.copy();
    await answer('/api/lottup/backup', backup());
    expect(question).toContain(ADDRESS);
    await answer('http://10.0.0.2/api/system/info', { hostname: 'nerdoctaxe', pools: [{ id: 1, stratumURL: 'old', stratumUser: 'someone' }] });
    const req = await answer('http://10.0.0.2/api/system', '');
    http.expectOne('http://10.0.0.2/api/system/restart').error(new ProgressEvent('error'));   // it's restarting
    await done;
    expect(req.method).toBe('PATCH');
    expect(req.body).toEqual({
      pools: [{ id: 0, stratumURL: 'public-pool.io', stratumPort: 3333, stratumUser: `${ADDRESS}.nerdoctaxe`, stratumPassword: 'x' }],
      primaryPoolIndex: 0, secondaryPoolIndex: 0, useFallbackStratum: 0,
    });
    expect(c.results[0].state).toBe('done');
  });

  it('names the pool that will really be used, and the other one', async () => {
    const other = '1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2';
    const b = backup();
    b.settings.pools.push({ id: 1, stratumURL: 'backup.example', stratumPort: 3333, stratumUser: `${other}.gamma`, stratumPassword: 'x' });
    (window.confirm as jasmine.Spy).and.callFake((q: string) => { question = q; return false; });
    c.pools = true;
    let done = c.copy();
    await answer('/api/lottup/backup', b);        // set to mine on its backup pool
    await done;
    expect(question).toContain(`They will mine to ${other} on backup.example`);
    expect(question).toContain(`The other pool: ${ADDRESS} on public-pool.io`);
    b.settings.useFallbackStratum = 0;
    done = c.copy();
    await answer('/api/lottup/backup', b);
    await done;
    expect(question).toContain(`They will mine to ${ADDRESS} on public-pool.io`);
    expect(question).toContain(`The other pool: ${other} on backup.example`);
  });

  it('keeps the worker name on a pool account too', async () => {
    c.pools = true; c.tariff = false; c.alerts = false;
    const b = backup();
    b.settings.pools[0].stratumUser = 'account.gamma';
    const done = c.copy();
    await answer('/api/lottup/backup', b);
    await answer('http://10.0.0.2/api/system/info', { hostname: 'nerd', pools: [{ id: 0, stratumURL: 'x', stratumUser: 'account.nerd1' }] });
    const req = await answer('http://10.0.0.2/api/system', '');
    await answer('http://10.0.0.2/api/system/restart', '');
    await done;
    expect((req.body as any).pools[0].stratumUser).toBe('account.nerd1');
  });

  it('says what a miner with other firmware did not take', async () => {
    c.pools = true;
    const done = c.copy();
    await answer('/api/lottup/backup', backup());
    await answer('http://10.0.0.2/api/lottup/settings', 'x', { status: 404, statusText: 'Not found' });
    await answer('http://10.0.0.2/api/system/info', { stratumURL: 'old firmware' });
    await done;
    expect(c.results[0].state).toBe('failed');
    expect(c.results[0].messages).toEqual(['Tariff and alerts need Lottup AxeOS on that miner', 'Its firmware is too old to copy pools to']);
  });

  it('leaves a locked miner alone', async () => {
    c.pools = true;
    const done = c.copy();
    await answer('/api/lottup/backup', backup());
    await answer('http://10.0.0.2/api/lottup/settings', 'Locked', { status: 403, statusText: 'Forbidden' });
    await done;
    http.verify();
    expect(c.results[0].state).toBe('failed');
  });

  it('changes nothing without a yes', async () => {
    (window.confirm as jasmine.Spy).and.returnValue(false);
    const done = c.copy();
    await answer('/api/lottup/backup', backup());
    await done;
    http.verify();
    expect(c.results).toEqual([]);
    expect(c.busy).toBeFalse();
  });
});
