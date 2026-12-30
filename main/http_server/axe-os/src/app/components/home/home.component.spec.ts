import 'chartjs-adapter-moment';
import { ComponentFixture, TestBed } from '@angular/core/testing';
import { HomeComponent } from './home.component';
import { provideHttpClient } from '@angular/common/http';
import { provideToastr } from 'ngx-toastr';
import { ReactiveFormsModule, FormsModule } from '@angular/forms';
import { NoopAnimationsModule } from '@angular/platform-browser/animations';
import { Title } from '@angular/platform-browser';
import { provideRouter } from '@angular/router';
import { AppChartComponent } from 'src/app/components/chart/app-chart.component';
import { TooltipDirective } from 'src/app/directives/tooltip.directive';
import { DropdownComponent } from 'src/app/components/dropdown/dropdown.component';
import { ProgressbarComponent } from 'src/app/components/progressbar/progressbar.component';
import { BehaviorSubject, of, Subject } from 'rxjs';

import { HashSuffixPipe } from 'src/app/pipes/hash-suffix.pipe';
import { DiffSuffixPipe } from 'src/app/pipes/diff-suffix.pipe';
import { DateAgoPipe } from 'src/app/pipes/date-ago.pipe';
import { AddressPipe } from 'src/app/pipes/address.pipe';
import { SatsPipe } from 'src/app/pipes/sats.pipe';
import { LottupNumberPipe } from 'src/app/pipes/lottup-number.pipe';
import { ByteSuffixPipe } from 'src/app/pipes/byte-suffix.pipe';
import { HeatmapLightnessPipe } from 'src/app/pipes/heatmap-lightness.pipe';

import { TooltipTextIconComponent } from 'src/app/components/tooltip-text-icon/tooltip-text-icon.component';
import { TooltipIconComponent } from 'src/app/components/tooltip-icon/tooltip-icon.component';
import { ConfettiComponent } from 'src/app/components/confetti/confetti.component';
import { SnowflakesComponent } from 'src/app/components/snowflakes/snowflakes.component';

import { SystemApiService } from 'src/app/services/system.service';
import { LiveDataService } from 'src/app/services/live-data.service';
import { ThemeService } from 'src/app/services/theme.service';
import { QuicklinkService } from 'src/app/services/quicklink.service';
import { LoadingService } from 'src/app/services/loading.service';
import { ShareRejectionExplanationService } from 'src/app/services/share-rejection-explanation.service';
import { LocalStorageService } from 'src/app/local-storage.service';
import { DashboardEditService } from 'src/app/services/dashboard-edit.service';
import { LayoutService } from 'src/app/layout/service/app.layout.service';
import { SystemInfo as ISystemInfo, SystemStatistics as ISystemStatistics } from 'src/app/generated/models';

const mockSystemInfo: ISystemInfo = {
  power_fault: '',
  blockFound: 0,
  sharesAccepted: 100,
  sharesRejected: 0,
  bestDiff: 1200000000,
  bestSessionDiff: 500000000,
  uptimeSeconds: 3600,
  hashRate: 500,
  hashRate_1m: 500,
  hashRate_10m: 500,
  hashRate_1h: 500,
  temp: 55,
  temp2: 0,
  vrTemp: 0,
  fanspeed: 80,
  fanrpm: 3000,
  fan2rpm: 0,
  power: 15,
  voltage: 5.0,
  nominalVoltage: 5.0,
  actualFrequency: 600,
  coreVoltageActual: 1.2,
  current: 0,
  coreVoltage: 0,
  maxPower: 20,
  poolConnectionInfo: 'Connected',
  responseTime: 45,
  responseShareBatch: 1,
  poolDifficulty: 1000,
  blockHeight: 800000,
  networkDifficulty: 5000000,
  scriptsig: 'test-scriptsig',
  coinbaseOutputs: [],
  coinbaseValueTotalSatoshis: 625000000,
  hashrateMonitor: {
    asics: [
      {
        errorCount: 0,
        errorHashrate: 0,
        domains: [500],
        total: 500
      }
    ]
  },
  showNewBlock: false,
  version: 'v2.1.2',
  boardVersion: 'v2.2',
  ssid: 'test-ssid',
  wifiStatus: 'Connected',
  wifiRSSI: -45,
  ipv4: '192.168.1.100',
  ipv6: 'fe80::1',
  macAddr: '00:11:22:33:44:55',
  cpuUsage: 12.5,
  freeHeap: 100000,
  freeHeapInternal: 50000,
  freeHeapSpiram: 50000,
  minFreeHeap: 40000,
  maxAllocHeap: 30000,
  axeOSVersion: 'v1.0.0',
  idfVersion: 'v5.1.0',
  stratumURL: 'stratum.pool.com',
  stratumUser: 'worker.name',
  stratumPort: 3333,
  stratumProtocol: 'SV1',
  fallbackStratumURL: 'fallback.pool.com',
  fallbackStratumUser: 'worker.fallback',
  fallbackStratumPort: 3333,
  fallbackStratumProtocol: 'SV1',
  isUsingFallbackStratum: false
} as any;

const mockSystemStatistics: ISystemStatistics = {
  labels: ['timestamp', 'hashrate', 'power'],
  statistics: [
    [Date.now() - 60000, 500, 15],
    [Date.now(), 500, 15]
  ],
  currentTimestamp: Date.now()
} as any;

const mockLiveDataService = {
  info$: new BehaviorSubject<ISystemInfo>(mockSystemInfo),
  connected$: of(true)
};

const mockSystemApiService = {
  getAsicSettings: () => of({ frequencyOptions: [100, 200, 300] }),
  getStatistics: () => of(mockSystemStatistics),
  updateSystem: () => of(null),
  restart: () => of(null),
  dismissBlockFound: () => of(null)
};

const mockLocalStorageService = {
  getItem: () => null,
  setItem: () => {},
  getBool: () => false,
  setBool: () => {},
  getObject: () => null,
  setObject: () => {},
  getNumber: () => null,
  setNumber: () => {},
  removeItem: () => {}
};


describe('HomeComponent', () => {
  let component: HomeComponent;
  let fixture: ComponentFixture<HomeComponent>;

  beforeEach(() => {
    TestBed.configureTestingModule({
      declarations: [
        HomeComponent,
        TooltipTextIconComponent,
        TooltipIconComponent,
        ConfettiComponent,
        SnowflakesComponent
      ],
      imports: [
        ReactiveFormsModule,
        FormsModule,
        NoopAnimationsModule,
        AppChartComponent,
        DropdownComponent,
        ProgressbarComponent,
        TooltipDirective,
        HashSuffixPipe,
        LottupNumberPipe,
        DiffSuffixPipe,
        DateAgoPipe,
        AddressPipe,
        SatsPipe,
        ByteSuffixPipe,
        HeatmapLightnessPipe
      ],
      providers: [
        provideRouter([]),
        provideHttpClient(),
        provideToastr(),
        { provide: SystemApiService, useValue: mockSystemApiService },
        { provide: LiveDataService, useValue: mockLiveDataService },
        ThemeService,
        QuicklinkService,
        Title,
        LoadingService,
        ShareRejectionExplanationService,
        { provide: LocalStorageService, useValue: mockLocalStorageService },
        DashboardEditService,
        LayoutService
      ]
    });
    fixture = TestBed.createComponent(HomeComponent);
    component = fixture.componentInstance;
    fixture.detectChanges();
  });

  it('should create', () => {
    expect(component).toBeTruthy();
  });

  it('rates the miner good, medium or poor, the worst check deciding', () => {
    const base = { ...mockSystemInfo, power_fault: undefined, expectedHashrate: 1000, hashRate: 1000, hashRate_1m: 1000, hashRate_10m: 1000, errorPercentage: 1, power: 15, ASICModel: 'BM1370' } as any;
    expect(component.performance(base)).toBe('good');
    expect(component.performance({ ...base, hashRate_10m: 940 })).toBe('medium');
    expect(component.performance({ ...base, hashRate_10m: 840 })).toBe('poor');
    expect(component.performance({ ...base, errorPercentage: 3.5 })).toBe('medium');
    expect(component.performance({ ...base, errorPercentage: 6.5 })).toBe('poor');
    // Energy against the chip's nominal 15 J/TH: medium over 1.3 times (19.5), poor over twice (30).
    expect(component.performance({ ...base, power: 19 })).toBe('good');
    expect(component.performance({ ...base, power: 21 })).toBe('medium');
    expect(component.performance({ ...base, power: 31 })).toBe('poor');
    expect(component.performance({ ...base, power_fault: 'Power fault' })).toBe('poor');
    // No verdict before there is an expected hashrate or any hashing.
    expect(component.performance({ ...base, expectedHashrate: 0 })).toBeUndefined();
    expect(component.performance({ ...base, hashRate: 0, hashRate_1m: 0, hashRate_10m: 0 })).toBeUndefined();
    // Falls back to the shorter averages right after a start.
    expect(component.performance({ ...base, hashRate_10m: 0, hashRate_1m: 900 })).toBe('medium');
  });

  it('judges energy against the nominal figure of the chip type', () => {
    const base = { ...mockSystemInfo, power_fault: undefined, expectedHashrate: 1000, hashRate: 1000, hashRate_1m: 1000, hashRate_10m: 1000, errorPercentage: 1 } as any;
    // A BM1366 (21.5 J/TH nominal) running normally is good, where a BM1370 at the same figure is not.
    expect(component.performance({ ...base, ASICModel: 'BM1366', power: 25 })).toBe('good');
    expect(component.performance({ ...base, ASICModel: 'BM1370', power: 25 })).toBe('medium');
    expect(component.performance({ ...base, ASICModel: 'BM1366', power: 29 })).toBe('medium');
    expect(component.performance({ ...base, ASICModel: 'BM1366', power: 44 })).toBe('poor');
    expect(component.performance({ ...base, ASICModel: 'BM1397', power: 50 })).toBe('good');
    // A chip type without a nominal figure is not judged on energy.
    expect(component.performance({ ...base, ASICModel: 'BM9999', power: 90 })).toBe('good');
  });

  it('keeps the rating steady when a value hovers around a threshold', () => {
    const base = { ...mockSystemInfo, power_fault: undefined, expectedHashrate: 1000, hashRate: 1000, hashRate_1m: 1000, hashRate_10m: 1000, errorPercentage: 1, power: 15, ASICModel: 'BM1370' } as any;
    // Shown as good: 3.4% errors is not enough to drop, 3.6% is.
    expect(component.performance(base, 3.4, 'good')).toBe('good');
    expect(component.performance(base, 3.6, 'good')).toBe('medium');
    // Shown as medium: has to come down to 2.5% to be good again.
    expect(component.performance(base, 2.7, 'medium')).toBe('medium');
    expect(component.performance(base, 2.4, 'medium')).toBe('good');
    expect(component.performance({ ...base, hashRate_10m: 940 }, 1, 'good')).toBe('good');
    expect(component.performance({ ...base, hashRate_10m: 920 }, 1, 'good')).toBe('medium');
    expect(component.performance(base, 5.8, 'poor')).toBe('poor');
    expect(component.performance(base, 5.4, 'poor')).toBe('medium');
  });

  it('judges errors on their five-minute average, not on one reading', () => {
    const base = { ...mockSystemInfo, power_fault: undefined, expectedHashrate: 1000, hashRate: 1000, hashRate_1m: 1000, hashRate_10m: 1000, errorPercentage: 1.5, power: 15, ASICModel: 'BM1370' } as any;
    component['errorSamples'] = [];
    (component as any).rating = undefined;
    for (let i = 0; i < 20; i++) component['updateRating'](base, i * 5000);
    expect(component.rating).toBe('good');
    // One spike to 5% barely moves the average.
    component['updateRating']({ ...base, errorPercentage: 5 }, 100_000);
    expect(component.rating).toBe('good');
    // Five minutes of 5% does.
    for (let i = 0; i < 70; i++) component['updateRating']({ ...base, errorPercentage: 5 }, 105_000 + i * 5000);
    expect(component.rating).toBe('medium');
  });

  it('knows the nominal efficiency of each chip type', () => {
    const of = (model: string) => component.nominalEfficiency({ ...mockSystemInfo, ASICModel: model } as any);
    expect(of('BM1370')).toBe(15);
    expect(of('BM1368')).toBe(17.5);
    expect(of('BM1366')).toBe(21.5);
    expect(of('BM1397')).toBe(40);
    expect(of('BM9999')).toBeUndefined();
  });

  it('shows no electricity cost until a price is set', () => {
    expect(component.hasPrices).toBeFalse();
    expect(component.electricityCost(100, 1)).toBe('');
    component.electricity = { price: 0, cheapPrice: 0, currency: 'EUR' };
    expect(component.hasPrices).toBeFalse();
  });

  it('works out the electricity cost per day, week, month and year', () => {
    component.electricity = { price: 0.25, cheapPrice: 0, currency: 'EUR' };
    expect(component.hasPrices).toBeTrue();
    // 100 W around the clock is 2.4 kWh a day.
    expect(component.costPeriods.map(p => component.electricityCost(100, p.days)))
      .toEqual(['0.60', '4.20', '18.26', '219']);
  });

  it('uses the cheap-hours price for the part of the day it applies to', () => {
    component.electricity = { price: 0.30, cheapPrice: 0.10, currency: 'EUR' };
    component['cheapWindow'] = { cheapStart: 0, cheapEnd: 720 };
    // Half the day at 0.10 and half at 0.30 averages 0.20 per kWh.
    expect(component.electricityCost(100, 1)).toBe('0.48');
  });

  it('uses the device presets for frequency messages', () => {
    const info = { ...mockSystemInfo, frequency: 100 };
    const error = { duration: 0, startTime: null };
    component.handleSystemMessages(info, error, [100, 200, 300]);
    expect(component.messages.some(message => message.type === 'FREQUENCY_LOW')).toBeFalse();
    component.handleSystemMessages({ ...info, frequency: 99 }, error, [100, 200, 300]);
    expect(component.messages.some(message => message.type === 'FREQUENCY_LOW')).toBeTrue();
    component.handleSystemMessages(info, error, [100, 200, 300]);
    expect(component.messages.some(message => message.type === 'FREQUENCY_LOW')).toBeFalse();
  });

  it('keeps telemetry and messages live while settings load and after settings fail', () => {
    fixture.destroy();
    const settings = new Subject<{ frequencyOptions: number[] }>();
    spyOn(mockSystemApiService, 'getAsicSettings').and.returnValue(settings);
    mockLiveDataService.info$.next({ ...mockSystemInfo, frequency: 100 });
    fixture = TestBed.createComponent(HomeComponent);
    component = fixture.componentInstance;
    fixture.detectChanges();

    expect(component.messages.some(message => message.type === 'FREQUENCY_LOW')).toBeFalse();
    expect(component['latestInfo']?.frequency).toBe(100);
    settings.next({ frequencyOptions: [100, 200, 300] });
    mockLiveDataService.info$.next({ ...mockSystemInfo, frequency: 99 });
    expect(component.messages.some(message => message.type === 'FREQUENCY_LOW')).toBeTrue();

    settings.error(new Error('Settings unavailable'));
    expect(component.messages.some(message => message.type === 'FREQUENCY_LOW')).toBeFalse();
    mockLiveDataService.info$.next({ ...mockSystemInfo, frequency: 0 });
    expect(component.messages.some(message => message.type === 'FREQUENCY_LOW')).toBeTrue();
  });

  it('should render the dashboard widgets and dropdowns when info is loaded', () => {
    fixture.detectChanges();
    const element = fixture.nativeElement;
    // Verify that the dropdowns inside *ngIf are rendered
    expect(element.querySelector('app-dropdown')).toBeTruthy();
  });

  describe('stale data and visibility state', () => {
    it('should set stale data error when visible and last message is old', () => {
      spyOnProperty(document, 'visibilityState', 'get').and.returnValue('visible');

      component['lastMessageTime'] = Date.now() - 10000;
      component.systemInfoError$.next({ duration: 0, startTime: null });

      component['checkStaleData']();

      expect(component.systemInfoError$.value.duration).toBe(10);
    });

    it('should NOT set stale data error when hidden and last message is old', () => {
      spyOnProperty(document, 'visibilityState', 'get').and.returnValue('hidden');

      component['lastMessageTime'] = Date.now() - 10000;
      component.systemInfoError$.next({ duration: 0, startTime: null });

      component['checkStaleData']();

      expect(component.systemInfoError$.value.duration).toBe(0);
    });

    it('should reset lastMessageTime and clear stale error when transitioning to visible', () => {
      spyOnProperty(document, 'visibilityState', 'get').and.returnValue('visible');

      const initialTime = Date.now() - 10000;
      component['lastMessageTime'] = initialTime;
      component.systemInfoError$.next({ duration: 10, startTime: initialTime });

      component.onVisibilityChange();

      expect(component.systemInfoError$.value.duration).toBe(0);
      expect(component.systemInfoError$.value.startTime).toBeNull();
      expect(component['lastMessageTime']).toBeGreaterThan(initialTime);
    });
  });
});
