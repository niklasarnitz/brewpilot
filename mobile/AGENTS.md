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
| `theme/` | Colors |

Tests sit next to the code as `*.test.mjs`.

## Rules

- Run `npm run check` before you finish. It runs lint, typecheck and tests, like CI.
- Style with Tailwind classes in `className`, not with `style` or `StyleSheet`. Only Skia, `@expo/ui` and Reanimated components keep a `style` prop.
- Use the theme tokens in `tailwind.config.js`. Add a token instead of an arbitrary value.
- Wrap handlers in `useCallback` instead of passing inline functions.
- For input use `TextField` or `NumberField` from `components/ui/field`. A bare `@expo/ui` input only reacts to taps on the text itself.
- At most one `primary` action per page: the likely next step. Everything that deletes or resets is `destructive`.
- To open another page use `LinkRow`, not a button.
- While waiting, an action changes its label. Loading shows a line of text.
- `ios/` and `android/` are generated. Never edit them. Configure native behavior in `app.json` and `plugins/`.
- Add packages with `npx expo install <package>`, so the version fits the SDK. Prefer Expo modules over third-party libraries.
- Expo changes with every SDK. Before using an Expo or React Native API, check the docs for the `expo` version in `package.json`, at `https://docs.expo.dev/versions/v<major>.0.0/`.
