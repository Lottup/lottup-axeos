import { Component, OnDestroy } from '@angular/core';
import { Subject, takeUntil } from 'rxjs';
import { SystemInfo as ISystemInfo } from 'src/app/generated/models';
import { LiveDataService } from 'src/app/services/live-data.service';

// Lottup AxeOS: how each ASIC is doing, averaged over the last minute.

type State = 'good' | 'errors' | 'low' | 'off';

export interface IChip {
  hashrate: number;   // GH/s
  percent: number;    // of what one chip should do
  error: number;      // %
  domains: number[];  // GH/s
  state: State;
}

interface ISample {
  time: number;
  chips: { total: number; error: number; domains: number[] }[];
}

const AVERAGE_MS = 60000;
const LOW_PERCENT = 75;
const OFF_PERCENT = 5;
const HIGH_ERROR = 5;

@Component({
  selector: 'app-chips',
  templateUrl: './chips.component.html',
  standalone: false
})
export class ChipsComponent implements OnDestroy {
  public info?: ISystemInfo;
  public chips: IChip[] = [];
  public expected = 0;

  public readonly labels: Record<State, string> = {
    good: 'Good', errors: 'Many errors', low: 'Low hashrate', off: 'Not hashing',
  };
  public readonly colors: Record<State, string> = {
    good: '#22c55e', errors: '#f59e0b', low: '#f59e0b', off: '#ef4444',
  };

  private samples: ISample[] = [];
  private frequency?: number;
  private destroy$ = new Subject<void>();

  constructor(liveData: LiveDataService) {
    liveData.info$.pipe(takeUntil(this.destroy$)).subscribe(info => this.update(info, Date.now()));
  }

  update(info: ISystemInfo, now: number) {
    this.info = info;
    const asics = info.hashrateMonitor?.asics ?? [];

    // Values from before a pause or a new frequency would skew the average
    if (info.miningPaused || info.frequency !== this.frequency) this.samples = [];
    this.frequency = info.frequency;

    this.samples.push({
      time: now,
      chips: asics.map(a => ({ total: a.total ?? 0, error: a.errorHashrate ?? 0, domains: a.domains ?? [] })),
    });
    this.samples = this.samples.filter(s => now - s.time <= AVERAGE_MS && s.chips.length === asics.length);

    this.expected = asics.length ? (info.expectedHashrate ?? 0) / asics.length : 0;
    const mean = (pick: (s: ISample) => number) => this.samples.reduce((sum, s) => sum + pick(s), 0) / this.samples.length;
    this.chips = asics.map((asic, i) => {
      const hashrate = mean(s => s.chips[i].total);
      const error = hashrate > 0 ? mean(s => s.chips[i].error) / hashrate * 100 : 0;
      const percent = this.expected > 0 ? hashrate / this.expected * 100 : 0;
      const state: State = percent < OFF_PERCENT ? 'off' : percent < LOW_PERCENT ? 'low' : error > HIGH_ERROR ? 'errors' : 'good';
      return { hashrate, percent, error, state, domains: (asic.domains ?? []).map((_, d) => mean(s => s.chips[i].domains[d] ?? 0)) };
    });
  }

  get goodCount(): number {
    return this.chips.filter(c => c.state === 'good').length;
  }

  /** Width of a domain bar: 100% is an equal part of what the chip should do. */
  domainWidth(chip: IChip, domain: number): number {
    const expected = this.expected / (chip.domains.length || 1);
    return expected > 0 ? Math.min(100, domain / expected * 100) : 0;
  }

  ngOnDestroy() {
    this.destroy$.next();
    this.destroy$.complete();
  }
}
