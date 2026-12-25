import { TestBed, discardPeriodicTasks, fakeAsync, tick } from '@angular/core/testing';
import { HttpClient } from '@angular/common/http';
import { of, throwError } from 'rxjs';

import { ChipsComponent } from './chips.component';
import { HashSuffixPipe } from 'src/app/pipes/hash-suffix.pipe';
import { LottupNumberPipe } from 'src/app/pipes/lottup-number.pipe';
import { LiveDataService } from 'src/app/services/live-data.service';

const asic = (total: number, errorHashrate = 0) =>
  ({ total, errorHashrate, errorCount: 0, domains: [total / 2, total / 2] });

const info = (asics: any[], extra: any = {}): any =>
  ({ expectedHashrate: 1000 * asics.length, frequency: 600, miningPaused: false, temp: 60, temp2: 61, coreVoltage: 1150, hashrateMonitor: { asics }, ...extra });

describe('ChipsComponent', () => {
  let remote: (url: string) => any;

  beforeEach(() => { localStorage.removeItem('SWARM_DATA'); remote = () => throwError(() => new Error('unreachable')); });
  afterEach(() => localStorage.removeItem('SWARM_DATA'));

  function create(first: any) {
    TestBed.configureTestingModule({
      declarations: [ChipsComponent],
      imports: [HashSuffixPipe, LottupNumberPipe],
      providers: [
        { provide: LiveDataService, useValue: { info$: of(first) } },
        { provide: HttpClient, useValue: { get: (url: string) => remote(url) } },
      ],
    });
    const fixture = TestBed.createComponent(ChipsComponent);
    fixture.detectChanges();
    return fixture;
  }

  it('rates every chip against its share of the expected hashrate', () => {
    const fixture = create(info([asic(1000), asic(600), asic(0), asic(1000, 80)]));
    expect(fixture.componentInstance.chips.map(c => c.state)).toEqual(['good', 'low', 'off', 'errors']);
    expect(fixture.nativeElement.textContent).toContain('1 / 4');
    expect(fixture.nativeElement.textContent).toContain('Not hashing');
  });

  it('averages over a minute and starts over at a new frequency', () => {
    const c = create(info([asic(0)])).componentInstance;
    const now = Date.now();
    c.update(info([asic(1000)]), now + 1000);
    expect(c.chips[0].hashrate).toBe(500);
    c.update(info([asic(1000)]), now + 70000);
    expect(c.chips[0].hashrate).toBe(1000);
    c.update(info([asic(400)], { frequency: 700 }), now + 71000);
    expect(c.chips[0].hashrate).toBe(400);
  });

  it('shows this miner only, without a heading, when there is no swarm', () => {
    const fixture = create(info([asic(1000)], { hostname: 'own' }));
    expect(fixture.componentInstance.miners.length).toBe(1);
    expect(fixture.nativeElement.querySelector('h3')).toBeNull();
  });

  it('shows the chips of the other miners of the swarm', fakeAsync(() => {
    localStorage.setItem('SWARM_DATA', JSON.stringify([
      { connectionAddress: '192.168.1.20', hostname: 'peer.local' },
      { connectionAddress: '192.168.1.30', hostname: 'gone' },
      { connectionAddress: '192.168.1.40', hostname: 'old' },
      { connectionAddress: window.location.hostname, hostname: 'own' },
    ]));
    let peerChip = asic(600);
    remote = url =>
      url === 'http://192.168.1.20/api/system/info' ? of(info([peerChip, asic(1000)], { hostname: 'peer' })) :
      url === 'http://192.168.1.40/api/system/info' ? of({ hostname: 'old', version: 'v1' }) :
      throwError(() => new Error('unreachable'));

    const fixture = create(info([asic(1000)], { hostname: 'own' }));
    const c = fixture.componentInstance;
    tick();
    fixture.detectChanges();

    expect(c.miners.map(m => m.name)).toEqual(['own', 'peer', 'gone', 'old']);
    expect(c.miners[1].chips.map(x => x.state)).toEqual(['low', 'good']);
    expect(c.miners[2].unreachable).toBeTrue();
    const text = fixture.nativeElement.textContent.replace(/\s+/g, ' ');
    expect(text).toContain('ownThis miner');
    expect(text).toContain('1 / 2');
    expect(text).toContain("This miner doesn't answer.");
    expect(text).toContain("This miner doesn't report its chips.");

    // The next round is averaged in, and a miner that comes back is shown again
    peerChip = asic(1000);
    tick(5000);
    expect(c.miners[1].chips[0].hashrate).toBe(800);

    fixture.destroy();
    discardPeriodicTasks();
  }));
});
