import React, {useRef} from 'react';

const minimum = 120;
const maximum = 720;

export function PointNameResizeHandle({width, onResize}) {
  const drag = useRef(null);
  const resize = value => onResize(Math.max(minimum, Math.min(maximum, Math.round(value))));
  const finish = () => {drag.current = null;};
  return <span className="ps-point-column-resize" role="separator" aria-label="调整点名称列宽" aria-orientation="vertical"
    aria-valuemin={minimum} aria-valuemax={maximum} aria-valuenow={width} tabIndex={0} title="拖动或用左右方向键调整点名称列宽"
    onPointerDown={event => {
      if (event.button !== 0) return;
      event.preventDefault();
      drag.current = {x:event.clientX, width};
      event.currentTarget.setPointerCapture(event.pointerId);
    }}
    onPointerMove={event => {if (drag.current) resize(drag.current.width + event.clientX - drag.current.x);}}
    onPointerUp={finish} onPointerCancel={finish} onLostPointerCapture={finish}
    onKeyDown={event => {
      const value = event.key === 'ArrowLeft' ? width - 10 : event.key === 'ArrowRight' ? width + 10
        : event.key === 'Home' ? minimum : event.key === 'End' ? maximum : null;
      if (value === null) return;
      event.preventDefault();
      resize(value);
    }}/>
}
