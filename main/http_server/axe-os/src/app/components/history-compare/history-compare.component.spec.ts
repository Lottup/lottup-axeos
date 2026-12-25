import { ComponentFixture, TestBed } from '@angular/core/testing';
import { FormsModule } from '@angular/forms';
import { provideHttpClient } from '@angular/common/http';
import { HttpTestingController, provideHttpClientTesting } from '@angular/common/http/testing';

import { HistoryCompareComponent, IPeriod } from './history-compare.component';
import { LottupNumberPipe } from 'src/app/pipes/lottup-number.pipe';
import { LottupI18nService } from 'src/app/services/lottup-i18n.service';

describe('HistoryCompareComponent', () => {
  let fixture: ComponentFixture<HistoryCompareComponent>;
  let c: HistoryCompareComponent;
  let http: HttpTestingController;
  const at = new Date('2026-12-10T12:00').getTime() / 1000;
  const period = (extra: Partial<IPeriod> = {}): IPeriod =>
    ({ records: 96, intervalSeconds: 900, hashrate: 1200, power: 18, temp: 60, vrTemp: 65, fanspeed: 50, errorPercentage: 0.5, ...extra });

  const compare = (before: IPeriod, after: IPeriod, days = 1) => {
    c.moment = '2026-12-10T12:00';
    c.days = days;
    c.compare();
    http.expectOne(`/api/lottup/history/period?from=${at - days * 86400}&to=${at}`).flush(before);
    http.expectOne(`/api/lottup/history/period?from=${at}&to=${at + days * 86400}`).flush(after);
    fixture.detectChanges();
    return fixture.nativeElement.textContent.replace(/\s+/g, '');
  };
  const verdict = (label: string) => c.rows.find(r => r.label === label)?.verdict;

  beforeEach(() => {
    TestBed.configureTestingModule({
      declarations: [HistoryCompareComponent],
      imports: [FormsModule, LottupNumberPipe],
      providers: [provideHttpClient(), provideHttpClientTesting()],
    });
    http = TestBed.inject(HttpTestingController);
    fixture = TestBed.createComponent(HistoryCompareComponent);
    c = fixture.componentInstance;
  });

  it('writes the numbers in the interface language', () => {
    const i18n = TestBed.inject(LottupI18nService);
    try {
      i18n.setLang('pt');
      const text = compare(period({ hashrate: 12000 }), period({ hashrate: 12600, temp: 52 }));
      expect(text).toContain('12000GH/s12600GH/s+5,0%');
      expect(text).toContain('60,0°C52,0°C-8,0°C');
    } finally {
      i18n.setLang('en');
    }
  });

  it('asks for the same length before and after, and compares them', () => {
    const text = compare(period(), period({ hashrate: 1260, temp: 52, fanspeed: 60, errorPercentage: 0.52 }), 7);
    expect(text).toContain('1,200GH/s1,260GH/s+5.0%');
    expect(text).toContain('60.0°C52.0°C-8.0°C');
    expect(text).toContain('15.0J/TH14.3J/TH-4.8%');
    expect(verdict('Hashrate')).toBe('better');
    expect(verdict('Efficiency')).toBe('better');
    expect(verdict('ASIC temperature')).toBe('better');
    expect(verdict('Fan')).toBe('worse');
    expect(verdict('Power')).toBe('same');
    expect(verdict('ASIC errors')).toBe('same');
    expect(c.uneven).toBeFalse();
  });

  it('leaves out a sensor the board does not have, and warns when one side is short', () => {
    compare(period({ vrTemp: 0 }), period({ vrTemp: 0, records: 12 }));
    expect(verdict('Regulator temperature')).toBeUndefined();
    expect(c.uneven).toBeTrue();
    expect(c.hoursOf(c.after)).toBe(3);
  });

  it('needs an hour of mining on both sides', () => {
    expect(compare(period(), { records: 2, intervalSeconds: 900 })).toContain('Notenoughdata');
    expect(c.rows).toEqual([]);
  });
});
