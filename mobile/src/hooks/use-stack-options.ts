import { useColors } from '@/theme/colors';

// The look of the pages below a tab.
export function useStackOptions() {
  const { page } = useColors();
  return {
    contentStyle: { backgroundColor: page },
    headerStyle: { backgroundColor: page },
    headerShadowVisible: false,
    headerBackButtonDisplayMode: 'minimal',
  } as const;
}
