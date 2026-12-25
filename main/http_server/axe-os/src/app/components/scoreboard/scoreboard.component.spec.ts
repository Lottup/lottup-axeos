import { provideRouter } from '@angular/router';
import { DateAgoPipe } from 'src/app/pipes/date-ago.pipe';
import { DiffSuffixPipe } from 'src/app/pipes/diff-suffix.pipe';
import { LottupDatePipe } from 'src/app/pipes/lottup-date.pipe';
import { TooltipDirective } from 'src/app/directives/tooltip.directive';
import { CommonModule } from '@angular/common';
import { LocalStorageService } from 'src/app/local-storage.service';
import { LoadingService } from 'src/app/services/loading.service';
import { SystemApiService } from 'src/app/services/system.service';
import { HttpClient, provideHttpClient } from '@angular/common/http';
import { IScoreboardView, ScoreboardComponent } from './scoreboard.component';
import { ComponentFixture, TestBed } from '@angular/core/testing';
import { firstValueFrom, of, throwError } from 'rxjs';

describe('ScoreboardComponent', () => {
  let component: ScoreboardComponent;
  let fixture: ComponentFixture<ScoreboardComponent>;
  const NET = 134676186573113;
  const now = () => Math.floor(Date.now() / 1000);
  const share = (difficulty: number, ago = 3 * 86400): any =>
    ({ difficulty, job_id: 'j', extranonce2: 'e', ntime: now() - ago, nonce: 'n' + difficulty, version_bits: 'v' });
  const own = [share(682893669), share(85484885, 3600), ...Array.from({ length: 18 }, (_, i) => share(4000000 - i * 1000))];
  const peer = [share(900000000), share(5000000)];

  const clear = () => ['SWARM_DATA', 'SCOREBOARD_VIEW', 'SCOREBOARD_SORTING'].forEach(k => localStorage.removeItem(k));

  function create(swarm?: any[], stored?: any) {
    clear();
    if (swarm) localStorage.setItem('SWARM_DATA', JSON.stringify(swarm));
    if (stored) localStorage.setItem('SCOREBOARD_VIEW', JSON.stringify(stored));
    TestBed.configureTestingModule({
      declarations: [ScoreboardComponent],
      imports: [CommonModule, TooltipDirective, DiffSuffixPipe, DateAgoPipe, LottupDatePipe],
      providers: [
        provideRouter([]),
        provideHttpClient(),
        LoadingService,
        LocalStorageService,
        { provide: SystemApiService, useValue: {
          getScoreboard: () => of(own),
          getInfo: () => of({ hostname: 'own', hashRate: 1300, hashRate_10m: 1370, networkDifficulty: NET, bestSessionDiff: 2170779 }),
        } },
      ]
    });
    spyOn(TestBed.inject(HttpClient), 'get').and.callFake(((url: string) => {
      if (url.startsWith('http://192.168.1.20/')) {
        return of(url.endsWith('/scoreboard') ? peer : { hostname: 'peer', hashRate: 630, networkDifficulty: NET });
      }
      return throwError(() => new Error('unreachable'));
    }) as any);
    fixture = TestBed.createComponent(ScoreboardComponent);
    component = fixture.componentInstance;
    fixture.detectChanges();
  }
  const view = () => firstValueFrom(component.view$) as Promise<IScoreboardView>;
  const text = () => fixture.nativeElement.textContent.replace(/\s+/g, ' ');

  afterEach(() => { fixture.destroy(); clear(); });

  it('should create', () => {
    create();
    expect(component).toBeTruthy();
  });

  it('says how close the shares came and how often to expect a better one', async () => {
    create();
    const v = await view();
    fixture.detectChanges();
    expect(v.rows.length).toBe(20);
    expect(component.oneIn(v.best, v.networkDifficulty)).toBe('1/197,000');
    expect(component.oneIn(NET * 2, NET)).toBe('1/1');
    // 682893669 * 2^32 hashes at 1.37 TH/s
    expect(component.every(v.best, v.hashrate)).toBe('25 days');
    expect(component.every(v.entry, v.hashrate)).toBe('3 hours, 28 minutes');
    expect(component.every(v.best, 0)).toBe('');
    expect(component.every(NET, 1370)).toBe('13388 years');
    expect(component.closeness(NET, NET)).toBeCloseTo(100, 5);
    expect(component.closeness(1e7, 1e14)).toBeCloseTo(50, 5);
    expect(text()).toContain('Best share: 682.89 M, 1/197,000 of a block');
    expect(text()).toContain('Best since the last restart: 2.17 M');
    expect(v.rows.filter(r => r.isNew).map(r => r.rank)).toEqual([1]);
  });

  it('keeps the raw share fields behind Details', async () => {
    create();
    await view();
    fixture.detectChanges();
    expect(text()).not.toContain('ExtraNonce2');
    component.toggle('details');
    await view();
    fixture.detectChanges();
    expect(text()).toContain('ExtraNonce2');
    expect(localStorage.getItem('SCOREBOARD_VIEW')).toContain('"details":true');
  });

  it('combines the miners of the swarm, and goes on without one that is off', async () => {
    create([{ connectionAddress: '192.168.1.20', hostname: 'peer' }, { connectionAddress: '192.168.1.30', hostname: 'gone' },
      { connectionAddress: window.location.hostname, hostname: 'own' }]);
    expect(component.others.map(o => o.name)).toEqual(['peer', 'gone']);
    expect(component.allMiners).toBeTrue();
    const v = await view();
    fixture.detectChanges();
    expect(v.miners).toBe(2);
    expect(v.rows.length).toBe(20);
    expect(v.rows.slice(0, 3).map(r => `${r.rank} ${r.miner}`)).toEqual(['0 peer', '1 own', '2 own']);
    expect(v.rows.filter(r => r.miner === 'peer').length).toBe(2);
    expect(v.hashrate).toBe(2000);
    expect(text()).toContain('Miners that answered: 2 / 3');

    component.toggle('allMiners');
    expect((await view()).rows[0].miner).toBe('own');
    expect(localStorage.getItem('SCOREBOARD_VIEW')).toContain('"allMiners":false');
  });

  it('stays on this miner only when that was chosen before', async () => {
    create([{ connectionAddress: '192.168.1.20', hostname: 'peer' }], { allMiners: false });
    expect(component.allMiners).toBeFalse();
    expect((await view()).rows[0].difficulty).toBe(682893669);
  });

  it('has no button for all miners without a swarm', async () => {
    create();
    await view();
    fixture.detectChanges();
    expect(text()).not.toContain('All miners');
  });
});
