import { TestBed } from '@angular/core/testing';
import { of } from 'rxjs';

import { ChipsComponent } from './chips.component';
import { HashSuffixPipe } from 'src/app/pipes/hash-suffix.pipe';
import { LottupNumberPipe } from 'src/app/pipes/lottup-number.pipe';
import { LiveDataService } from 'src/app/services/live-data.service';

const asic = (total: number, errorHashrate = 0) =>
  ({ total, errorHashrate, errorCount: 0, domains: [total / 2, total / 2] });

const info = (asics: any[], extra: any = {}): any =>
  ({ expectedHashrate: 1000 * asics.length, frequency: 600, miningPaused: false, temp: 60, temp2: 61, coreVoltage: 1150, hashrateMonitor: { asics }, ...extra });

describe('ChipsComponent', () => {
  function create(first: any) {
    TestBed.configureTestingModule({
      declarations: [ChipsComponent],
      imports: [HashSuffixPipe, LottupNumberPipe],
      providers: [{ provide: LiveDataService, useValue: { info$: of(first) } }],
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
});
