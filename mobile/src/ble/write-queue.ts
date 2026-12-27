// Runs jobs one after another. The machine handles one Bluetooth request at a time.
export class WriteQueue {
  private pending = 0;
  private tail: Promise<unknown> = Promise.resolve();
  private readonly closed: () => boolean;

  constructor(closed: () => boolean) {
    this.closed = closed;
  }

  get busy() {
    return this.pending > 0;
  }

  add<T>(job: () => Promise<T>): Promise<T> {
    if (this.closed()) return Promise.reject(new Error('Disconnected'));
    this.pending++;
    const run = this.tail.then(() => this.run(job));
    this.tail = run.catch(() => {});
    return run;
  }

  private async run<T>(job: () => Promise<T>) {
    try {
      if (this.closed()) throw new Error('Disconnected');
      return await job();
    } finally {
      this.pending--;
    }
  }
}
