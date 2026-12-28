import { ComponentFixture, TestBed } from '@angular/core/testing';
import { FormsModule } from '@angular/forms';
import { NO_ERRORS_SCHEMA } from '@angular/core';
import { provideHttpClient } from '@angular/common/http';
import { HttpTestingController, provideHttpClientTesting } from '@angular/common/http/testing';
import { provideToastr } from 'ngx-toastr';

import { AutotuneComponent } from './autotune.component';

describe('AutotuneComponent', () => {
  let fixture: ComponentFixture<AutotuneComponent>;
  let http: HttpTestingController;

  beforeEach(() => {
    jasmine.clock().install();
    TestBed.configureTestingModule({
      declarations: [AutotuneComponent],
      imports: [FormsModule],
      providers: [provideHttpClient(), provideHttpClientTesting(), provideToastr()],
      schemas: [NO_ERRORS_SCHEMA],
    });
    http = TestBed.inject(HttpTestingController);
    fixture = TestBed.createComponent(AutotuneComponent);
  });

  afterEach(() => {
    fixture.destroy();
    jasmine.clock().uninstall();
  });

  function poll(status: object) {
    jasmine.clock().tick(3000);
    http.match('/api/autotune').filter(r => !r.cancelled).forEach(r => r.flush({ state: 'idle', message: '', ...status }));
    fixture.detectChanges();
  }

  it("starts from the board's power limit, then leaves it to the user", () => {
    const c = fixture.componentInstance;
    poll({ defaultMaxPower: 160, maxPowerLimit: 200 });
    expect(c.maxPower).toBe(160);
    expect(fixture.nativeElement.textContent).toContain('This board allows up to 200 W');
    c.maxPower = 120;
    poll({ defaultMaxPower: 160, maxPowerLimit: 200 });
    expect(c.maxPower).toBe(120);
  });

  it('offers a frequency per chip only on a board with several chips', () => {
    const c = fixture.componentInstance;
    poll({});
    expect(fixture.nativeElement.textContent).not.toContain('Give each chip its own frequency');
    c.start();
    expect(http.expectOne(r => r.method === 'POST').request.body.perChip).toBe(false);

    poll({ chipOffsets: [0, 0, 0, 0, 0, 0, 0, 0] });
    expect(fixture.nativeElement.textContent).toContain('Give each chip its own frequency');
    expect(fixture.nativeElement.textContent).not.toContain('Each chip against the common frequency');
    c.start();
    expect(http.expectOne(r => r.method === 'POST').request.body.perChip).toBe(true);
    c.perChip = false;
    c.start();
    expect(http.expectOne(r => r.method === 'POST').request.body.perChip).toBe(false);
  });

  it('shows how far each chip is from the common frequency', () => {
    poll({ chipOffsets: [6.25, 0, -12.5, 0] });
    const values = [...fixture.nativeElement.querySelectorAll('span.mr-3')].map((e: Element) => e.textContent?.trim());
    expect(fixture.nativeElement.textContent).toContain('Each chip against the common frequency (MHz):');
    expect(values).toEqual(['+6.25', '0', '-12.5', '0']);
  });

  it('keeps 25 W when the firmware sends no limit', () => {
    poll({});
    expect(fixture.componentInstance.maxPower).toBe(25);
    expect(fixture.nativeElement.textContent).not.toContain('This board allows');
  });
});
