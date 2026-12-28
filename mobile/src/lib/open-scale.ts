// The machine lets go of the scale 10 s after the last request, so a lost close or a crash never keeps it connected.
const renewMs = 2000;

// Keeps the scale connected for a page that shows its weight, while the app is in front. Returns how to end it.
export function holdScale({ open, close, awake, onOpen }: {
  open: () => Promise<unknown>; close: () => Promise<unknown>; awake: () => boolean; onOpen: () => void;
}) {
  let active = true;
  let timer: ReturnType<typeof setTimeout>;
  async function renew() {
    // A failed request is repeated anyway, and the page already shows a lost connection.
    const opened = awake() && await open().then(() => true, () => false);
    if (!active) return;
    if (opened) onOpen();
    timer = setTimeout(() => void renew(), renewMs);
  }
  void renew();
  return () => {
    active = false;
    clearTimeout(timer);
    void close().catch(() => {});
  };
}
