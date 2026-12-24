import { ComponentFixture, TestBed } from '@angular/core/testing';
import { provideHttpClient } from '@angular/common/http';
import { HttpTestingController, provideHttpClientTesting } from '@angular/common/http/testing';

import { LostTicketsComponent } from './lost-tickets.component';

describe('LostTicketsComponent', () => {
  let fixture: ComponentFixture<LostTicketsComponent>;
  let http: HttpTestingController;
  const H = 3600;

  const show = (hours: number, answer: object) => {
    fixture.componentRef.setInput('hours', hours);
    fixture.detectChanges();
    http.expectOne(`/api/lottup/history/lost?hours=${hours}`).flush(answer);
    fixture.changeDetectorRef.markForCheck();
    fixture.detectChanges();
    return fixture.nativeElement.textContent.replace(/\s+/g, ' ');
  };

  beforeEach(() => {
    TestBed.configureTestingModule({
      declarations: [LostTicketsComponent],
      providers: [provideHttpClient(), provideHttpClientTesting()],
    });
    http = TestBed.inject(HttpTestingController);
    fixture = TestBed.createComponent(LostTicketsComponent);
  });

  it('adds up the time off and the time on without mining', () => {
    const text = show(720, { seconds: 720 * H, offSeconds: 25 * H, offTimes: 3, longestOffSeconds: 20 * H, idleSeconds: 4 * H, hashrate: 1200 });
    expect(text).toContain('95.9%');          // 691 of 720 hours
    expect(text).toContain('3 times, the longest 20 h');
    expect(text).toContain('125.3 PH');       // 29 h at 1.2 TH/s
    expect(text).not.toContain('of the last');
  });

  it("doesn't round a small loss up to 100%", () => {
    expect(show(720, { seconds: 720 * H, offSeconds: 1000, offTimes: 1, longestOffSeconds: 1000, idleSeconds: 0, hashrate: 1200 })).toContain('99.9%');
  });

  it('says so when nothing was lost, and how far back the history goes', () => {
    const text = show(720, { seconds: 60 * H, offSeconds: 0, offTimes: 0, longestOffSeconds: 0, idleSeconds: 0, hashrate: 1200 });
    expect(text).toContain('100%');
    expect(text).toContain('of the last 2.5 days');
  });

  it('shows nothing without history', () => {
    expect(show(24, {}).trim()).toBe('');
  });
});
