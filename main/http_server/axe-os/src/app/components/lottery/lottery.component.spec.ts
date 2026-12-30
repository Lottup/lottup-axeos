import { ComponentFixture, TestBed } from '@angular/core/testing';
import { NO_ERRORS_SCHEMA } from '@angular/core';
import { provideHttpClient } from '@angular/common/http';
import { HttpTestingController, provideHttpClientTesting } from '@angular/common/http/testing';

import { LotteryComponent } from './lottery.component';
import { DiffSuffixPipe } from 'src/app/pipes/diff-suffix.pipe';
import { LottupDatePipe } from 'src/app/pipes/lottup-date.pipe';
import { LottupNumberPipe } from 'src/app/pipes/lottup-number.pipe';
import { LottupI18nService } from 'src/app/services/lottup-i18n.service';

const own = { hostname: 'octaxe', macAddr: 'AA', hashRate: 9000, hashRate_1h: 9000, power: 140, networkDifficulty: 1e14,
  bestDiff: 5e9, bestSessionDiff: 1e9, blockFound: 0, totalHashes: 1e18, uptimeSeconds: 100 };

describe('LotteryComponent', () => {
  let fixture: ComponentFixture<LotteryComponent>;
  let http: HttpTestingController;

  function start(swarm?: any[]) {
    localStorage.removeItem('LOTTUP_LOTTERY_SCOPE');
    if (swarm) localStorage.setItem('SWARM_DATA', JSON.stringify(swarm));
    else localStorage.removeItem('SWARM_DATA');
    TestBed.configureTestingModule({
      declarations: [LotteryComponent],
      imports: [DiffSuffixPipe, LottupDatePipe, LottupNumberPipe],
      providers: [provideHttpClient(), provideHttpClientTesting()],
      schemas: [NO_ERRORS_SCHEMA],
    });
    http = TestBed.inject(HttpTestingController);
    fixture = TestBed.createComponent(LotteryComponent);
  }

  async function settle() {
    await new Promise(r => setTimeout(r, 10));   // the first tick of the timers
  }

  function reply(url: string, body: any) {
    http.match(r => r.url === url).forEach(r => body === null ? r.error(new ProgressEvent('error')) : r.flush(body));
  }

  function replyOwn() {
    reply('/api/system/info', own);
    reply('/api/system/scoreboard', [{ difficulty: 5e9, ntime: 1 }]);
  }

  afterEach(() => {
    fixture.destroy();
    localStorage.removeItem('SWARM_DATA');
    localStorage.removeItem('LOTTUP_LOTTERY_SCOPE');
    localStorage.removeItem('LOTTUP_TEAM_ACHIEVEMENTS');
  });

  it('shows a block candidate with what the pool answered, and nothing without one', async () => {
    start();
    fixture.detectChanges();
    await settle();
    reply('/api/lottup/candidates', []);
    replyOwn();
    fixture.detectChanges();
    expect(fixture.nativeElement.querySelector('[data-testid="candidates"]')).toBeNull();
    fixture.componentInstance.candidates = [{ time: 1798500000, hash: '00000000000000000001abc', header: 'ff'.repeat(80), difficulty: 2e14, networkDifficulty: 1.5e14,
      pool: 'solo.ckpool.org:3333', job: '6a1f', extranonce2: '00000001', sent: 1, answer: 'rejected', answerMatched: 1, answerMs: 140, reason: 'Stale' }];
    fixture.detectChanges();
    const text = fixture.nativeElement.querySelector('[data-testid="candidates"]').textContent;
    expect(text).toContain('00000000000000000001abc');
    expect(text).toContain('solo.ckpool.org:3333');
    expect(text).toContain('Rejected');
    expect(text).toContain('Stale');
  });

  it('shows only this miner without a swarm', async () => {
    start();
    fixture.detectChanges();
    await settle();
    replyOwn();
    fixture.detectChanges();
    expect(fixture.componentInstance.miners.length).toBe(1);
    expect(fixture.nativeElement.textContent).toContain('Open Swarm once');
    expect(fixture.nativeElement.textContent).toContain('20,000 times');   // 1e14 / 5e9
  });

  it('shows how the electricity per block is calculated', async () => {
    start();
    reply('/api/lottup/settings', { electricity: { price: 0.3, cheapPrice: 0, currency: '€' }, schedule: { cheapStart: 0, cheapEnd: 0 } });
    fixture.detectChanges();
    await settle();
    replyOwn();
    fixture.detectChanges();
    // 140 W at 0.30 per kWh; 1e14 * 2^32 hashes at 9 TH/s
    expect(fixture.nativeElement.textContent).toContain('(368 € per year × 1,512 years) of electricity');
  });

  it('adds up the swarm and can switch to this miner', async () => {
    start([{ connectionAddress: '10.0.0.2' }, { connectionAddress: '10.0.0.3', hostname: 'old', bestDiff: 7e9 }, { connectionAddress: '10.0.0.4' }]);
    fixture.detectChanges();
    await settle();
    replyOwn();
    reply('http://10.0.0.2/api/system/info', { hostname: 'nerd', macAddr: 'BB', hashRate: 1000, bestDiff: '6.5G', bestSessionDiff: '1M', blockFound: 1 });
    reply('http://10.0.0.2/api/system/scoreboard', [{ difficulty: 6.5e9, ntime: 2 }]);
    reply('http://10.0.0.3/api/system/info', null);
    reply('http://10.0.0.3/api/system/scoreboard', null);
    reply('http://10.0.0.4/api/system/info', { ...own });   // this miner under its IP address
    reply('http://10.0.0.4/api/system/scoreboard', []);
    ['10.0.0.2', '10.0.0.3', '10.0.0.4'].forEach(ip => reply(`http://${ip}/api/lottup/achievements`, null));
    fixture.detectChanges();

    const c = fixture.componentInstance;
    expect(c.miners.map(m => m.name)).toEqual(['octaxe', 'nerd', 'old']);
    expect(c.hashesPerSecond).toBe(10000e9);
    expect(c.blocksFound).toBe(1);
    expect(c.bestDiff).toBe(7e9);
    expect(c.bestMiner).toBe('old');
    expect(c.top.map(s => s.miner)).toEqual(['nerd', 'octaxe']);
    expect(fixture.nativeElement.textContent).toContain('Offline');

    c.setScope('this');
    expect(c.hashesPerSecond).toBe(9000e9);
    expect(c.bestDiff).toBe(5e9);
    expect(c.blocksFound).toBe(0);
  });

  it('shows progress for every kind of achievement', () => {
    start();
    const c = fixture.componentInstance;
    const a = (kind: any, value: number, target: number) => ({ id: 'x', title: '', description: '', unlocked: 0, kind, value, target });
    expect(c.progressText(a('near', 86543, 100))).toBe('Closest so far: 1/86,543');
    expect(c.progressText(a('hashrate', 1230, 5000))).toBe('1.2 TH/s of 5.0 TH/s');
    expect(c.progress(a('hashrate', 1250, 5000))).toBe(0.25);
    expect(c.progressText(a('hashrate', 0, 5000))).toBe('No full hour yet');
    expect(c.progress(a('hashes', 25e18, 1e20))).toBe(0.25);
    expect(c.progressText(a('efficiency', 0, 15))).toBe('No full hour yet');
    expect(c.progress(a('efficiency', 0, 15))).toBe(0);
    expect(c.progress(a('efficiency', 20, 15))).toBe(0.75);
    expect(c.progressText(a('shares', 1234, 100000))).toBe('1,234 of 100,000');
    expect(c.progressText(a('nights', 3, 7))).toBe('3 of 7 nights');
  });

  it('writes numbers in the interface language, not the browser\'s', async () => {
    start();
    reply('/api/lottup/settings', { electricity: { price: 0.3, cheapPrice: 0, currency: '€' }, schedule: { cheapStart: 0, cheapEnd: 0 } });
    fixture.detectChanges();
    await settle();
    replyOwn();
    const i18n = TestBed.inject(LottupI18nService);
    const c = fixture.componentInstance;
    const a = (kind: any, value: number, target: number) => ({ id: 'x', title: '', description: '', unlocked: 0, kind, value, target });
    const plain = (text: string) => text.replace(/\s/g, ' ');
    try {
      i18n.setLang('pt');
      fixture.detectChanges();
      expect(plain(c.progressText(a('near', 86543, 100)))).toBe('Closest so far: 1/86 543');
      expect(plain(c.progressText(a('shares', 12345, 100000)))).toBe('12 345 of 100 000');
      expect(plain(c.timesAway)).toBe('20 000');
      expect(plain(fixture.nativeElement.textContent)).toContain('140,0 W');
    } finally {
      i18n.setLang('en');
    }
    fixture.detectChanges();
    expect(c.timesAway).toBe('20,000');
    expect(fixture.nativeElement.textContent).toContain('140.0 W');
  });

  it('unlocks team achievements and keeps them when a miner goes offline', async () => {
    start([{ connectionAddress: '10.0.0.2' }, { connectionAddress: '10.0.0.3' }]);
    fixture.detectChanges();
    await settle();
    replyOwn();
    expect(fixture.componentInstance.teamUnlockedCount).toBe(0);   // not a team yet
    reply('http://10.0.0.2/api/system/info', { hostname: 'b', macAddr: 'BB', hashRate: 1000 });
    reply('http://10.0.0.2/api/system/scoreboard', []);
    reply('http://10.0.0.2/api/lottup/achievements', []);
    reply('http://10.0.0.3/api/system/info', { hostname: 'c', macAddr: 'CC', hashRate: 500 });
    reply('http://10.0.0.3/api/system/scoreboard', []);
    reply('http://10.0.0.3/api/lottup/achievements', []);
    fixture.detectChanges();

    const c = fixture.componentInstance;
    const unlocked = () => c.teamAchievements.filter(a => a.unlocked).map(a => a.id);
    expect(unlocked()).toEqual(['team3', 'team10t']);
    expect(fixture.nativeElement.textContent).toContain('Team achievements');
    expect(fixture.nativeElement.textContent).toContain('Mining farm');
    c.others = c.others.slice(0, 1);
    expect(unlocked()).toEqual(['team3', 'team10t']);
    expect(Object.keys(JSON.parse(localStorage.getItem('LOTTUP_TEAM_ACHIEVEMENTS')!))).toEqual(['team3', 'team10t']);

    c.setScope('this');
    fixture.detectChanges();
    expect(fixture.nativeElement.textContent).not.toContain('Team achievements');
  });

  describe('with a second miner that has run longer', () => {
    const DAY = 86400;

    async function startTwo(ownHashes = 1e18, mine: any = [], theirs: any = []) {
      start([{ connectionAddress: '10.0.0.2' }]);
      spyOnProperty(fixture.componentInstance, 'wrappedYear', 'get').and.returnValue(2026);
      fixture.detectChanges();
      await settle();
      reply('/api/lottup/settings', { electricity: { price: 0.2, cheapPrice: 0, currency: 'EUR' }, schedule: { cheapStart: 0, cheapEnd: 0 } });
      reply('/api/system/info', { ...own, power: 100, uptimeSeconds: 10 * DAY, totalHashes: ownHashes });
      reply('/api/system/scoreboard', []);
      reply('http://10.0.0.2/api/system/info', { hostname: 'nerd', macAddr: 'BB', hashRate: 1000, power: 20, bestDiff: 8e9,
        blockFound: 1, totalHashes: ownHashes && 2e18, uptimeSeconds: 100 * DAY });
      reply('http://10.0.0.2/api/system/scoreboard', []);
      reply('/api/lottup/network', null);
      reply('/api/lottup/achievements', mine);
      reply('http://10.0.0.2/api/lottup/achievements', theirs);
      fixture.detectChanges();
      return fixture.componentInstance;
    }

    it('combines achievements: first to earn it, else the closest', async () => {
      const a = (id: string, value: number, unlocked: number, target = 1e10) => ({ id, title: id, description: '', kind: 'best', target, value, unlocked });
      const at = (y: number) => Date.UTC(y, 5, 1) / 1000;
      const c = await startTwo(1e18,
        [a('both', 2e10, at(2026)), a('other', 5e9, 0), a('locked', 5e9, 0), a('mine', 2e10, at(2026))],
        [a('both', 2e10, at(2025)), a('other', 2e10, at(2026)), a('locked', 8e9, 0), a('mine', 1e9, 0)]);
      expect(c.achievements.map(x => [x.id, x.miner, !!x.unlocked])).toEqual(
        [['both', 'nerd', true], ['other', 'nerd', true], ['locked', 'nerd', false], ['mine', 'octaxe', true]]);
      expect(c.unlockedCount).toBe(3);
      expect(c.wrappedAchievements.map(x => x.id).sort()).toEqual(['mine', 'other']);   // 'both' was first earned in 2025
      c.setScope('this');
      expect(c.unlockedCount).toBe(2);
      expect(c.achievements.every(x => x.miner === 'octaxe')).toBeTrue();
    });

    it('still adds up a miner whose firmware has no achievements', async () => {
      const c = await startTwo(1e18, [], null);
      expect(c.miners.length).toBe(2);
      expect(c.achievements).toEqual([]);
    });

    /** Everything written on the Wrapped picture, without downloading it. */
    async function pictureText(): Promise<string> {
      const fillText = spyOn(CanvasRenderingContext2D.prototype, 'fillText');
      spyOn(HTMLCanvasElement.prototype, 'toBlob');
      await fixture.componentInstance.wrappedImage();
      return fillText.calls.allArgs().map(a => a[0]).join('\n');
    }

    it('shows the longest uptime and adds up the hashes', async () => {
      const c = await startTwo();
      expect(c.timeMining).toBe(100 * DAY);
      expect(c.totalHashes).toBe(3e18);
      c.setScope('this');
      expect(c.timeMining).toBe(10 * DAY);
      expect(c.totalHashes).toBe(1e18);
    });

    it('estimates the chance per miner when no hashes are reported', async () => {
      const c = await startTwo(0);
      const hashes = 9000e9 * 10 * DAY + 1000e9 * 100 * DAY;
      expect(c.lifetimeChance).toBeCloseTo(-Math.expm1(-hashes / (1e14 * 2 ** 32)), 12);
    });

    it('counts energy and cost over each miner\'s own uptime', async () => {
      const c = await startTwo();
      expect(c.wrappedKwh).toBeCloseTo(24 + 48, 6);   // 100 W for 10 days, 20 W for 100 days
      expect(parseFloat(c.wrappedCost.replace(',', '.'))).toBeCloseTo(14.4, 2);
      c.setScope('this');
      expect(c.wrappedKwh).toBeCloseTo(24, 6);
    });

    it('makes the Wrapped card follow the choice', async () => {
      const c = await startTwo();
      const card = () => fixture.nativeElement.querySelector('.lt-wrapped').textContent;
      expect(card()).toContain(c.duration(100 * DAY));
      expect(card()).toContain('all your miners');
      c.setScope('this');
      fixture.detectChanges();
      expect(card()).toContain(c.duration(10 * DAY));
      expect(card()).not.toContain('all your miners');
    });

    it('makes the Wrapped picture cover all miners', async () => {
      const c = await startTwo();
      const text = await pictureText();
      expect(text).toContain('2 miners');
      expect(text).toContain(c.diff(8e9));
      expect(text).toContain(c.duration(100 * DAY));
      expect(text).toContain('72 kWh');
      expect(text).toContain('Blocks found: 1!');
    });

    it('makes the Wrapped picture cover only this miner', async () => {
      const c = await startTwo();
      c.setScope('this');
      const text = await pictureText();
      expect(text).toContain('octaxe');
      expect(text).not.toContain('2 miners');
      expect(text).toContain(c.diff(5e9));
      expect(text).toContain('24 kWh');
      expect(text).not.toContain('Blocks found');
    });
  });
});
