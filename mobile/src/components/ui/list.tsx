import type { Ref } from 'react';
import { FlatList, type FlatListProps } from 'react-native';
import { tv } from '@/components/ui/variants';

const list = tv({
  slots: { base: '', content: '' },
  variants: {
    kind: {
      page: { base: 'bg-page', content: 'gap-3 px-4 pb-5 ios:px-5' },
      // Inverted, the end is the top: few entries start there.
      feed: { base: 'flex-1 rounded-3xl bg-card', content: 'grow justify-end gap-2 p-4' },
    },
  },
});

export type ListRef<T> = FlatList<T>;

type ListProps<T> = Omit<FlatListProps<T>, 'className' | 'contentContainerClassName' | 'contentContainerStyle' | 'inverted' | 'style'> & Readonly<{
  // A page fills the screen. A feed is a card that takes its data newest first, and starts and stays at the newest entry below.
  kind: 'feed' | 'page';
  ref?: Ref<ListRef<T>>;
}>;

// For entries that can grow in number. It only renders those near the screen. Short lists use Column.
export function List<T>({ kind, ...props }: ListProps<T>) {
  const { base, content } = list({ kind });
  return (
    <FlatList
      className={base()}
      contentContainerClassName={content()}
      contentInsetAdjustmentBehavior={kind === 'page' ? 'automatic' : undefined}
      inverted={kind === 'feed'}
      {...props}
    />
  );
}
