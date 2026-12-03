/** A flat line that comes back to life: the product in one glyph. */
export function BrandMark({ className }: { className?: string }) {
  return (
    <svg viewBox="0 0 28 28" className={className} role="img" aria-label="MachinaEdge">
      <rect
        x="1"
        y="1"
        width="26"
        height="26"
        rx="4"
        fill="none"
        stroke="currentColor"
        strokeWidth="1.5"
        opacity="0.55"
      />
      <path
        d="M4 15h6l2-7 4 13 2.5-6H24"
        fill="none"
        stroke="currentColor"
        strokeWidth="2"
        strokeLinecap="round"
        strokeLinejoin="round"
      />
    </svg>
  );
}
