import { useCallback, useRef, type Ref } from "react";
import { Pressable } from "react-native";
import {
  Host,
  TextInput,
  type TextInputProps,
  type TextInputRef,
} from "@expo/ui";
import { tv } from "@/components/ui/variants";

const field = tv({ base: "min-h-12 justify-center rounded-xl bg-page" });

// The native input is only as tall as its text, so taps on the rest of the box would miss it.
// The box itself focuses the input, which makes the whole visible field tappable.
export function Field({
  ref,
  className,
  ...props
}: Readonly<
  TextInputProps & { ref?: Ref<TextInputRef | null>; className?: string }
>) {
  const input = useRef<TextInputRef | null>(null);

  const attach = useCallback(
    (value: TextInputRef | null) => {
      input.current = value;
      if (typeof ref === "function") ref(value);
      else if (ref) ref.current = value;
    },
    [ref],
  );

  const focus = useCallback(() => input.current?.focus(), []);

  return (
    <Pressable
      accessible={false}
      disabled={props.editable === false}
      onPress={focus}
      className={field({ className })}
    >
      <Host matchContents={{ vertical: true }} style={{ width: "100%" }}>
        <TextInput ref={attach} {...props} />
      </Host>
    </Pressable>
  );
}
