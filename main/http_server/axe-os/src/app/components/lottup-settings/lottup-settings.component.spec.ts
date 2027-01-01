import { ComponentFixture, TestBed } from '@angular/core/testing';
import { NO_ERRORS_SCHEMA } from '@angular/core';
import { FormsModule } from '@angular/forms';
import { provideHttpClient } from '@angular/common/http';
import { HttpTestingController, provideHttpClientTesting } from '@angular/common/http/testing';
import { provideToastr } from 'ngx-toastr';

import { LottupSettingsComponent } from './lottup-settings.component';

describe('LottupSettingsComponent pool advisor', () => {
  const TEST = '/api/lottup/pools/test';
  const settings = (ownServer = '') => ({
    hasPassword: false, unlocked: true, unlockSecondsLeft: 0,
    alerts: {}, watchdog: {}, electricity: {}, summary: { enabled: true, time: 540 }, payout: {},
    health: { enabled: true, cooling: {} }, quiet: { start: 0, end: 0 }, schedule: { cheapStart: 0, cheapEnd: 0 }, screen: { start: 0, end: 0 },
    poolAdvisor: { ownServer },
  });
  const pool = (host: string, extra = {}) => ({ host, port: 3333, solo: true, configured: false, own: false, ...extra });
  let fixture: ComponentFixture<LottupSettingsComponent>;
  let c: LottupSettingsComponent;
  let http: HttpTestingController;

  beforeEach(() => {
    TestBed.configureTestingModule({
      declarations: [LottupSettingsComponent],
      imports: [FormsModule],
      providers: [provideHttpClient(), provideHttpClientTesting(), provideToastr()],
      schemas: [NO_ERRORS_SCHEMA],
    });
    http = TestBed.inject(HttpTestingController);
    fixture = TestBed.createComponent(LottupSettingsComponent);
    c = fixture.componentInstance;
    http.expectOne('/api/lottup/settings').flush(settings());
  });

  afterEach(() => fixture.destroy());

  const answer = (host: string, result: object) => {
    const req = http.expectOne(TEST);   // only one test runs at a time
    expect(req.request.body).toEqual({ host, port: 3333 });
    req.flush({ ...pool(host), ...result });
  };

  it('saves your own server first, then tests one server at a time, fastest first', () => {
    c.ownServer = ' 192.168.1.20 ';
    c.testPools();
    const save = http.expectOne('/api/lottup/settings');
    expect(save.request.body).toEqual({ poolAdvisor: { ownServer: '192.168.1.20' } });
    save.flush(settings('192.168.1.20:3333'));
    expect(c.ownServer).toBe('192.168.1.20:3333');

    http.expectOne('/api/lottup/pools').flush({ pools: [pool('192.168.1.20', { own: true }), pool('slow'), pool('down'), pool('fast')] });
    answer('192.168.1.20', { own: true, connectMs: 1, ms: 0 });
    answer('slow', { ms: 100 });
    answer('down', { error: 'timed out' });
    expect(c.poolsTested).toBe(3);
    expect(c.fastestPool).toBeUndefined();
    answer('fast', { connectMs: 30, ms: 20 });

    expect(c.testingPools).toBeFalse();
    expect(c.poolTest!.map(p => p.host)).toEqual(['192.168.1.20', 'fast', 'slow', 'down']);
    expect(c.fastestPool!.host).toBe('fast');
    fixture.detectChanges();
    const text = fixture.nativeElement.textContent;
    expect(text).toContain('< 1 ms');
    expect(text).toContain('your own server');
  });

  it('reads the members of the Telegram chat and ticks them into the allow list', () => {
    c.alerts = { ...c.alerts!, telegramToken: 'new-token', telegramChatId: '-100123', telegramAllowed: '111' };
    c.readMembers();
    const save = http.expectOne('/api/lottup/settings');
    expect(save.request.body).toEqual({ alerts: { telegramToken: 'new-token', telegramChatId: '-100123' } });
    save.flush(settings());
    http.expectOne('/api/lottup/telegram/members').flush({
      members: [{ id: '111', name: 'Ana Silva', username: 'ana', admin: true }, { id: '222', name: '', username: 'rui', admin: false }],
      error: 'Bad Request: something',
    });
    expect(c.alerts!.telegramAllowed).toBe('111');   // the form is left as typed
    expect(c.isAllowed('111')).toBeTrue();
    expect(c.isAllowed('11')).toBeFalse();
    c.toggleAllowed('222');
    expect(c.alerts!.telegramAllowed).toBe('111, 222');
    c.toggleAllowed('111');
    expect(c.alerts!.telegramAllowed).toBe('222');
    fixture.detectChanges();
    const text = fixture.nativeElement.textContent;
    expect(text).toContain('Ana Silva (111)');
    expect(text).toContain('@rui (222)');
    expect(text).toContain('administrator');
    expect(text).toContain('Bad Request: something');
  });

  it('ranks by the answer, not by the connection to a nearby relay', () => {
    c.testPools();
    http.expectNone('/api/lottup/settings');
    http.expectOne('/api/lottup/pools').flush({ pools: [pool('relay'), pool('direct')] });
    answer('relay', { connectMs: 6, ms: 44 });
    answer('direct', { connectMs: 18, ms: 17 });
    expect(c.fastestPool!.host).toBe('direct');
  });

  it('goes on when one test fails', () => {
    c.testPools();
    http.expectOne('/api/lottup/pools').flush({ pools: [pool('a'), pool('b')] });
    http.expectOne(TEST).flush('', { status: 500, statusText: 'Error' });
    answer('b', { ms: 10 });
    expect(c.poolTest!.map(p => p.error)).toEqual([undefined, 'not tested']);
    expect(c.testingPools).toBeFalse();
  });
});
