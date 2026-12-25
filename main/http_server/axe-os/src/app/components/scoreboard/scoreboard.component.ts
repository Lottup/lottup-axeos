import { Component, OnInit, OnDestroy } from '@angular/core';
import { HttpClient } from '@angular/common/http';
import { Observable, Subject, catchError, forkJoin, merge, of, switchMap, map, shareReplay, timer, takeUntil, timeout, finalize } from 'rxjs';
import { SystemApiService } from 'src/app/services/system.service';
import { LoadingService } from 'src/app/services/loading.service';
import { LocalStorageService } from 'src/app/local-storage.service';
import { activeLang } from 'src/app/services/lottup-i18n.service';
import { DateAgoPipe } from 'src/app/pipes/date-ago.pipe';
import { ISystemScoreboardEntry } from 'src/models/ISystemScoreboard';

const SWARM_SORTING = 'SCOREBOARD_SORTING';
const SCOREBOARD_VIEW = 'SCOREBOARD_VIEW';
const SWARM_DATA = 'SWARM_DATA';   // written by the Swarm page
const LIST_SIZE = 20;              // what one miner keeps
const NEW_SECONDS = 86400;

// Lottup AxeOS: the scoreboard says what its numbers mean (how close each
// share came to a block, how often to expect a better one), can combine the
// miners of the Swarm, and keeps the raw share fields behind "Details".

export interface IScoreboardRow extends ISystemScoreboardEntry {
  miner: string;
  isNew: boolean;
}

interface IMinerInfo {
  hostname?: string;
  hashRate?: number;            // GH/s
  hashRate_10m?: number;
  networkDifficulty?: number;
  bestSessionDiff?: number;
}

export interface IScoreboardView {
  rows: IScoreboardRow[];
  miners: number;               // how many answered
  hashrate: number;             // GH/s, of the miners that answered
  networkDifficulty: number;
  best: number;
  entry: number;                // what a share needs to get on the list, 0 while it isn't full
  bestSession: number;
}

@Component({
  selector: 'app-scoreboard',
  templateUrl: './scoreboard.component.html',
  styleUrls: ['./scoreboard.component.scss'],
  standalone: false
})
export class ScoreboardComponent implements OnInit, OnDestroy {
  public view$: Observable<IScoreboardView>;
  public sortField: string = '';
  public sortDirection: 'asc' | 'desc' = 'asc';
  public details = false;
  public allMiners = false;
  public others: { name: string; url: string }[] = [];

  private refresh$ = new Subject<void>();
  private destroy$ = new Subject<void>();

  constructor(
    private systemService: SystemApiService,
    private loadingService: LoadingService,
    private localStorageService: LocalStorageService,
    private http: HttpClient,
  ) {
    const storedSorting = this.localStorageService.getObject(SWARM_SORTING) ?? {
      sortField: 'rank',
      sortDirection: 'asc'
    };
    this.sortField = storedSorting.sortField;
    this.sortDirection = storedSorting.sortDirection;

    const storedView = this.localStorageService.getObject(SCOREBOARD_VIEW) ?? {};
    this.details = !!storedView.details;
    this.others = this.swarmMiners();
    // All miners, unless "This miner only" was chosen before
    this.allMiners = storedView.allMiners !== false && this.others.length > 0;

    this.view$ = merge(timer(0, 5000), this.refresh$).pipe(
      switchMap(() => this.load().pipe(
        finalize(() => this.loadingService.loading$.next(false))
      )),
      shareReplay({refCount: true, bufferSize: 1}),
      takeUntil(this.destroy$)
    );
  }

  /** The other miners the Swarm page knows. */
  private swarmMiners(): { name: string; url: string }[] {
    let devices: any[] = [];
    try { devices = JSON.parse(localStorage.getItem(SWARM_DATA) || '[]') || []; } catch { }
    return devices
      .filter(d => d?.connectionAddress && d.connectionAddress !== window.location.hostname)
      .map(d => ({ name: String(d.hostname || d.connectionAddress).replace(/\.local$/i, ''), url: `http://${d.connectionAddress}` }));
  }

  private load(): Observable<IScoreboardView> {
    const own = forkJoin({
      name: of(''),
      entries: this.systemService.getScoreboard(),
      info: (this.systemService.getInfo() as Observable<IMinerInfo>).pipe(catchError(() => of(undefined))),
    });
    const quiet = <T>(o: Observable<T>) => o.pipe(timeout(4000), catchError(() => of(undefined)));
    const peers = this.allMiners ? this.others.map(m => forkJoin({
      name: of(m.name),
      entries: quiet(this.http.get<ISystemScoreboardEntry[]>(`${m.url}/api/system/scoreboard`)),
      info: quiet(this.http.get<IMinerInfo>(`${m.url}/api/system/info`)),
    })) : [];

    return forkJoin([own, ...peers]).pipe(map(miners => {
      const now = Date.now() / 1000;
      const answered = miners.filter(m => Array.isArray(m.entries));
      const ownName = miners[0].info?.hostname ?? '';
      const rows = answered
        .flatMap(m => (m.entries as ISystemScoreboardEntry[]).map(e => ({
          ...e,
          miner: m.name || ownName,
          since: now - e.ntime,
          isNew: now - e.ntime < NEW_SECONDS,
        })))
        .sort((a, b) => b.difficulty - a.difficulty)
        .slice(0, LIST_SIZE)
        .map((e, index) => ({ ...e, rank: index }));
      const infos = answered.map(m => m.info).filter((i): i is IMinerInfo => !!i);
      return {
        rows: this.sortData(rows, this.sortField, this.sortDirection),
        miners: answered.length,
        hashrate: infos.reduce((t, i) => t + (i.hashRate_10m || i.hashRate || 0), 0),
        networkDifficulty: Math.max(0, ...infos.map(i => i.networkDifficulty ?? 0)),
        best: rows[0]?.difficulty ?? 0,
        entry: rows.length >= LIST_SIZE ? rows[rows.length - 1].difficulty : 0,
        bestSession: Math.max(0, ...infos.map(i => i.bestSessionDiff ?? 0)),
      };
    }));
  }

  /** "1/197,000": how many times better the share had to be to find a block. */
  oneIn(difficulty: number, networkDifficulty: number): string {
    if (!(difficulty > 0) || !(networkDifficulty > 0)) return '';
    const times = networkDifficulty / difficulty;
    if (times <= 1) return '1/1';
    const digits = Math.max(0, Math.floor(Math.log10(times)) - 2);   // three significant digits
    const rounded = Math.round(times / 10 ** digits) * 10 ** digits;
    return `1/${new Intl.NumberFormat(activeLang() === 'pt' ? 'pt-PT' : 'en-US').format(rounded)}`;
  }

  /** Bar length. Logarithmic: each step of the same length is ten times as close. */
  closeness(difficulty: number, networkDifficulty: number): number {
    if (!(difficulty > 1) || !(networkDifficulty > 1)) return 0;
    return Math.min(100, 100 * Math.log10(difficulty) / Math.log10(networkDifficulty));
  }

  /** How long it takes on average to find a share of at least this difficulty. */
  every(difficulty: number, hashrate: number): string {
    if (!(difficulty > 0) || !(hashrate > 0)) return '';
    const seconds = difficulty * 2 ** 32 / (hashrate * 1e9);
    if (seconds >= 2 * 31536000) return `${Math.round(seconds / 31536000)} years`;
    if (seconds >= 2 * 86400) return `${Math.round(seconds / 86400)} days`;
    return DateAgoPipe.transform(Math.max(1, Math.round(seconds)), { strict: true, intervals: 2 });
  }

  toggle(what: 'details' | 'allMiners') {
    this[what] = !this[what];
    this.localStorageService.setObject(SCOREBOARD_VIEW, { details: this.details, allMiners: this.allMiners });
    this.refresh$.next();
  }

  sortBy(field: string) {
    this.sortDirection = this.sortField === field
      ? this.sortDirection === 'asc' ? 'desc' : 'asc'
      : 'asc';
    this.sortField = field;

    this.localStorageService.setObject(SWARM_SORTING, {
      sortField: this.sortField,
      sortDirection: this.sortDirection
    });
    this.refresh$.next();
  }

  private sortData<T extends ISystemScoreboardEntry>(data: T[], field: string, direction: 'asc' | 'desc'): T[] {
    if (!data || !field) {
      return data;
    }

    return [...data].sort((a, b) => {
      let valueA = a[field as keyof T];
      let valueB = b[field as keyof T];

      if (valueA < valueB) {
        return direction === 'asc' ? -1 : 1;
      } else if (valueA > valueB) {
        return direction === 'asc' ? 1 : -1;
      }
      return 0;
    });
  }

  ngOnInit() {
    this.loadingService.loading$.next(true);
  }

  ngOnDestroy() {
    this.destroy$.next();
    this.destroy$.complete();
  }
}
