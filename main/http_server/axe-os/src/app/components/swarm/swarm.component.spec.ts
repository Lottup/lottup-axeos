import { ComponentFixture, TestBed } from '@angular/core/testing';
import { FormsModule, ReactiveFormsModule } from '@angular/forms';
import { HttpClient, provideHttpClient } from '@angular/common/http';
import { provideToastr } from 'ngx-toastr';
import { of, throwError } from 'rxjs';

import { SwarmComponent } from './swarm.component';
import { ModalComponent } from '../modal/modal.component';
import { TooltipTextIconComponent } from 'src/app/components/tooltip-text-icon/tooltip-text-icon.component';
import { DropdownComponent } from 'src/app/components/dropdown/dropdown.component';
import { SliderComponent } from 'src/app/components/slider/slider.component';
import { TooltipDirective } from 'src/app/directives/tooltip.directive';

import { HashSuffixPipe } from 'src/app/pipes/hash-suffix.pipe';
import { DiffSuffixPipe } from 'src/app/pipes/diff-suffix.pipe';
import { DateAgoPipe } from 'src/app/pipes/date-ago.pipe';
import { AddressPipe } from 'src/app/pipes/address.pipe';
import { SatsPipe } from 'src/app/pipes/sats.pipe';
import { LottupNumberPipe } from 'src/app/pipes/lottup-number.pipe';

describe('SwarmComponent', () => {
  let component: SwarmComponent;
  let fixture: ComponentFixture<SwarmComponent>;
  let httpClient: HttpClient;

  beforeEach(() => {
    TestBed.configureTestingModule({
      declarations: [
        SwarmComponent,
        ModalComponent,
        TooltipTextIconComponent
      ],
      imports: [
        ReactiveFormsModule,
        FormsModule,
        TooltipDirective,
        DropdownComponent,
        SliderComponent,
        HashSuffixPipe,
        LottupNumberPipe,
        DiffSuffixPipe,
        DateAgoPipe,
        AddressPipe,
        SatsPipe
      ],
      providers: [
        provideHttpClient(),
        provideToastr()
      ]
    });
    
    httpClient = TestBed.inject(HttpClient);
    spyOn(httpClient, 'get').and.callFake(((url: string) => {
      if (url.includes('/api/system/info')) {
        return of({ ipv4: '192.168.1.1', version: 'v2.1.2' });
      }
      return of({});
    }) as any);

    fixture = TestBed.createComponent(SwarmComponent);
    component = fixture.componentInstance;
    fixture.detectChanges();
  });

  it('should create', () => {
    expect(component).toBeTruthy();
  });

  it('uses each peer\'s own presets for low and normal frequencies', () => {
    expect(component.getDeviceNotification({ frequency: 150, frequencyOptions: [100, 200] })).toBeUndefined();
    expect(component.getDeviceNotification({ frequency: 150, frequencyOptions: [200, 300] })?.msg).toBe('Frequency Low');
  });

  it('does not guess a minimum for a legacy peer or hide higher-priority faults', () => {
    expect(component.getDeviceNotification({ frequency: 100 })).toBeUndefined();
    expect(component.getDeviceNotification({ frequency: 0 })?.msg).toBe('Frequency Low');
    expect(component.getDeviceNotification({ frequency: 100, frequencyOptions: [200], overheat_mode: 1 })?.msg).toBe('Overheated');
    expect(component.getDeviceNotification({ frequency: 100, frequencyOptions: [200], miningPaused: true })?.msg).toBe('Paused');
  });

  it('should render swarm list details and custom components when devices are present', () => {
    component.swarm = [
      {
        address: 'bitaxe-1.local',
        displayName: 'Bitaxe 1',
        connectionAddress: '192.168.1.100',
        ASICModel: 'BM1366',
        deviceModel: 'Ultra',
        swarmColor: 'purple',
        asicCount: 1,
        hashRate: 500e9,
        sharesAccepted: 100,
        sharesRejected: 1,
        bestDiff: 1000,
        bestSessionDiff: 500,
        power: 15,
        temp: 55,
        version: 'v2.1.2',
        uptimeSeconds: 3600,
        poolDifficulty: 1000
      }
    ];
    fixture.detectChanges();

    const element = fixture.nativeElement;
    
    // Verify that components inside *ngIf are rendered
    expect(element.querySelector('app-slider')).toBeTruthy();
    expect(element.querySelector('app-modal')).toBeTruthy();
  });
});

describe('SwarmComponent own miner', () => {
  const own = { hostname: 'own', macAddr: 'AA', ipv4: '192.168.1.10', version: 'v1', hashRate: 1000, power: 15, bestDiff: 5 };
  const peer = { hostname: 'peer', macAddr: 'BB', ipv4: '192.168.1.20', version: 'v1', hashRate: 500, power: 10, bestDiff: 9 };
  let fixture: ComponentFixture<SwarmComponent>;

  /** `reachable`: what answers when the page calls the miners by IP address. */
  function open(reachable: Record<string, any>, stored?: any[], storedVersion = 'v1', savedHoursAgo?: number) {
    if (stored) {
      localStorage.setItem('SWARM_DATA', JSON.stringify(stored));
      localStorage.setItem('SWARM_VERSION', storedVersion);
      if (savedHoursAgo !== undefined) localStorage.setItem('SWARM_SAVED', String(Date.now() - savedHoursAgo * 3600 * 1000));
    }
    TestBed.configureTestingModule({
      declarations: [SwarmComponent, ModalComponent, TooltipTextIconComponent],
      imports: [ReactiveFormsModule, FormsModule, TooltipDirective, DropdownComponent, SliderComponent,
        HashSuffixPipe, DiffSuffixPipe, DateAgoPipe, AddressPipe, SatsPipe, LottupNumberPipe],
      providers: [provideHttpClient(), provideToastr()]
    });
    spyOn(TestBed.inject(HttpClient), 'get').and.callFake(((url: string) => {
      if (!url.startsWith('http')) return of({});   // the theme settings
      const host = new URL(url).hostname;
      const info = host === window.location.hostname ? own : reachable[host];
      if (!info) return throwError(() => new Error('unreachable'));
      return of(url.endsWith('/asic') ? { ASICModel: 'BM1370', deviceModel: 'Gamma', swarmColor: 'green', asicCount: 1 } : info);
    }) as any);
    fixture = TestBed.createComponent(SwarmComponent);
    fixture.detectChanges();
    return fixture.componentInstance;
  }

  const clear = () => ['SWARM_DATA', 'SWARM_VERSION', 'SWARM_SAVED', 'SWARM_SORTING', 'SWARM_GRID_VIEW'].forEach(k => localStorage.removeItem(k));
  beforeEach(clear);
  afterEach(() => { fixture.destroy(); clear(); });

  const storedPeer = { address: 'peer', connectionAddress: '192.168.1.20', ...peer };

  it('keeps the miners it knows after a firmware update when the list is under a day old', () => {
    const scan = spyOn(SwarmComponent.prototype, 'scanNetwork');
    const c = open({ '192.168.1.10': own, '192.168.1.20': peer }, [storedPeer], 'v0', 2);
    expect(scan).not.toHaveBeenCalled();
    expect(c.swarm.map(d => d.hostname).sort()).toEqual(['own', 'peer']);
    expect(Number(localStorage.getItem('SWARM_SAVED'))).toBeGreaterThan(Date.now() - 60000);
  });

  it('scans again after a firmware update when the list is over a day old', () => {
    const scan = spyOn(SwarmComponent.prototype, 'scanNetwork');
    open({ '192.168.1.10': own, '192.168.1.20': peer }, [storedPeer], 'v0', 25);
    expect(scan).toHaveBeenCalledTimes(1);
  });

  it('scans again after a firmware update when the list has no date', () => {
    const scan = spyOn(SwarmComponent.prototype, 'scanNetwork');
    open({ '192.168.1.10': own, '192.168.1.20': peer }, [storedPeer], 'v0');
    expect(scan).toHaveBeenCalledTimes(1);
  });

  it('keeps an older list while the firmware version is the same', () => {
    const scan = spyOn(SwarmComponent.prototype, 'scanNetwork');
    open({ '192.168.1.10': own, '192.168.1.20': peer }, [storedPeer], 'v1', 72);
    expect(scan).not.toHaveBeenCalled();
  });

  it('is listed and counted when the scan misses it', () => {
    const c = open({ '192.168.1.20': peer });
    expect(c.swarm.map(d => d.hostname).sort()).toEqual(['own', 'peer']);
    expect(c.swarm.find(d => d.hostname === 'own').deviceModel).toBe('Gamma');
    expect(c.totals).toEqual({ hashRate: 1500, power: 25, bestDiff: 9 });
  });

  it('is listed once when the scan finds it too', () => {
    const c = open({ '192.168.1.10': own, '192.168.1.20': peer });
    expect(c.swarm.map(d => d.hostname).sort()).toEqual(['own', 'peer']);
  });

  it('is added to a saved swarm without it', () => {
    const c = open({ '192.168.1.10': own, '192.168.1.20': peer }, [{ ...peer, address: 'peer', connectionAddress: '192.168.1.20' }]);
    expect(c.swarm.map(d => d.hostname).sort()).toEqual(['own', 'peer']);
    expect(JSON.parse(localStorage.getItem('SWARM_DATA')!).length).toBe(2);
  });

  it('replaces its entry under a previous IP address', () => {
    const c = open({ '192.168.1.10': own }, [{ ...own, address: 'own', ipv4: '192.168.1.99', connectionAddress: '192.168.1.99' }]);
    expect(c.swarm.map(d => d.connectionAddress)).toEqual(['192.168.1.10']);
  });

  it('can be removed only for other miners', () => {
    open({ '192.168.1.10': own, '192.168.1.20': peer });
    fixture.detectChanges();
    expect(fixture.nativeElement.querySelectorAll('.pi-trash').length).toBe(1);
  });
});
