import { TestBed, discardPeriodicTasks, fakeAsync, tick } from '@angular/core/testing';
import { provideHttpClient } from '@angular/common/http';
import { HttpTestingController, provideHttpClientTesting } from '@angular/common/http/testing';

import { SwarmTuningComponent } from './swarm-tuning.component';
import { LottupDatePipe } from 'src/app/pipes/lottup-date.pipe';

describe('SwarmTuningComponent', () => {
  beforeEach(() => TestBed.configureTestingModule({
    declarations: [SwarmTuningComponent],
    imports: [LottupDatePipe],
    providers: [provideHttpClient(), provideHttpClientTesting()],
  }));

  it('lists what was tuned on every miner, newest first, and skips a miner that does not answer', fakeAsync(() => {
    const fixture = TestBed.createComponent(SwarmTuningComponent);
    const http = TestBed.inject(HttpTestingController);
    fixture.componentInstance.miners = [
      { connectionAddress: '192.168.1.10', hostname: 'octaxe' },
      { connectionAddress: '192.168.1.11', hostname: 'gamma.local' },
      { connectionAddress: '192.168.1.12', hostname: 'off' },
    ];
    fixture.componentInstance.ngOnChanges();
    tick();
    http.expectOne('http://192.168.1.10/api/lottup/events').flush({ events: [
      { time: 300, type: 'tuning', text: 'Chip 2 down to 656.25 MHz (28.2% errors)' },
      { time: 250, type: 'boot', reason: 'power' },
      { time: 100, type: 'tuning', text: 'Autotune: 675 MHz / 1175 mV, 10692 GH/s valid, 15.4 J/TH' },
    ] });
    http.expectOne('http://192.168.1.11/api/lottup/events').flush({ events: [{ time: 200, type: 'tuning', text: 'Running hot: now 600 MHz / 1150 mV' }] });
    http.expectOne('http://192.168.1.12/api/lottup/events').error(new ProgressEvent('error'));
    fixture.detectChanges();
    discardPeriodicTasks();

    expect(fixture.componentInstance.rows!.map(r => `${r.miner} ${r.time}`)).toEqual(['octaxe 300', 'gamma 200', 'octaxe 100']);
    const text = fixture.nativeElement.textContent.replace(/\s+/g, ' ');
    expect(text).toContain('Chip 2 down to 656.25 MHz (28.2% errors)');
    expect(text).not.toContain('power');
  }));

  it('says so when nothing was tuned yet', fakeAsync(() => {
    const fixture = TestBed.createComponent(SwarmTuningComponent);
    fixture.componentInstance.miners = [{ connectionAddress: '192.168.1.10' }];
    fixture.componentInstance.ngOnChanges();
    tick();
    TestBed.inject(HttpTestingController).expectOne('http://192.168.1.10/api/lottup/events').flush({ events: [] });
    fixture.detectChanges();
    discardPeriodicTasks();
    expect(fixture.nativeElement.textContent).toContain('Nothing yet.');
  }));
});
