# BrewPilot app

Expo and React Native app that connects to the machine over Bluetooth only. The [root rules](../AGENTS.md) apply here too.

## Where things are

| Path in `src/` | Contents |
| --- | --- |
| `app/` | Screens (Expo Router). Every file here is a route, so keep other code outside. |
| `components/ui/` | Shared building blocks. Use these before adding new ones. |
| `components/` | Larger parts of screens |
| `ble/` | Bluetooth formats and transfers, see the [machine protocol](../docs/machine-protocol.md) |
| `hooks/`, `context/` | Connection and machine state |
| `lib/` | Logic without UI |
| `test/` | Helpers for tests |
| `theme/` | Colors |

Tests sit next to the code as `*.test.ts` and run with Vitest.

## Rules

- Run `npm run check` before you finish. It runs lint, typecheck and tests, like CI.
- Style with Tailwind classes in `className`, not with `style` or `StyleSheet`. Only Skia, `@expo/ui` and Reanimated components keep a `style` prop.
- Use the theme tokens in `tailwind.config.js`. Add a token instead of an arbitrary value.
- Never pass inline functions as props, also not in objects or spreads. Wrap handlers in `useCallback`. A row of a list that needs its own handler is its own component. ESLint finds most of these, not all.
- ESLint finds what to sort and how to write it, `npm run lint -- --fix` corrects most of it. Check every automatic fix that touches bytes, bigint or shown order. Turn a rule off in `eslint.config.js` with a reason. Use `eslint-disable` only for a single exception, also with a reason.
- Hermes has no `toSorted`, and no `toReversed` or `with` on typed arrays.
- Show a list that can grow, like shots or logs, with `List`. ESLint forbids `FlatList` elsewhere, but it can't tell when a `.map()` can grow. For a short list, use `VStack`, or `Rows` for label and value rows.
- Space a vertical stack with `VStack`, or with `spacing` on a `Card`, not with `gap-` classes. ESLint finds those. They stay for rows (`flex-row`) and for the content of a scroll view.
- For input use `TextField` or `NumberField` from `components/ui/field`. A bare `@expo/ui` input only reacts to taps on the text itself.
- At most one `primary` action per page: the likely next step. Everything that deletes or resets is `destructive`.
- To open another page use `LinkRow`, not a button. It asks first if there is unsaved input.
- Write numbers, durations and dates with `lib/format`. Times are entered in seconds and keep every ms the machine stores.
- Name a dose with `doseName` and show it with `DoseName`, which adds its key. Where only the symbol names the key, give screen readers `spokenDose`. Name a group only if `hasTwoGroups`.
- Say "shot" and "hot water", not "extraction", "pour" or "tea". Only the status of a running shot is "Extracting".
- Input is saved with one `Save` below the fields. Hold the fields in `useEdits`: it compares them with the stored values and keeps unsaved input when new ones are read.
- Actions that are not input (reset, pair, change mode) use `WriteAction` and write at once. A row that does this is a `WriteRow`: it always asks first, and a line above the rows says that they can be tapped.
- Show progress to a target with `ProgressBar`, a backflush with `WashProgress` and a scale with `ScaleStatus`. Current faults belong in `lib/faults`, which the Machine tab lists, not in banners.
- Pages that read or write machine commands use `CommandPage`. It reads, writes, refreshes and shows why buttons are off (`BlockHint`).
- While waiting, an action changes its label. Loading shows a line of text. Pull down refreshes, a button only appears after a failed read.
- Tests are type safe. Give fixtures the type the app uses. Compare values with `assert` from `@/test/assert`, which checks the type of the expected value and narrows; `expect` accepts anything there, so use it only for `.rejects`. For a fake of a large class, write `Partial<Device>` and cast that to `Device`, so the compiler still checks each member.
- `tsconfig.json` includes Node's types for the tests. `tsconfig.app.json` checks the app without them, because Hermes has no `Buffer`.
- `ios/` and `android/` are generated. Never edit them. Configure native behavior in `app.json` and `plugins/`.
- Add packages with `npx expo install <package>`, so the version fits the SDK. Prefer Expo modules over third-party libraries.
- Expo changes with every SDK. Before using an Expo or React Native API, check the docs for the `expo` version in `package.json`, at `https://docs.expo.dev/versions/v<major>.0.0/`.
