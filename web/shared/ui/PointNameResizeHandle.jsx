import React, {useRef,useState} from 'react';

function ColumnResizeHandle({label, width, onResize, onReset, minimum, maximum}) {
  const drag = useRef(null);
  const currentWidth = event => width ?? Math.round(event.currentTarget.parentElement.getBoundingClientRect().width);
  const resize = (value,start) => onResize(Math.max(minimum, Math.min(Math.max(maximum,start), Math.round(value))));
  const finish = () => {drag.current = null;};
  return <span className="ps-point-column-resize" role="separator" aria-label={`调整${label}列宽`} aria-orientation="vertical"
    aria-valuemin={minimum} aria-valuemax={maximum} aria-valuenow={width??undefined} tabIndex={0} title={`拖动或用左右方向键调整${label}列宽`}
    onPointerDown={event => {
      if (event.button !== 0) return;
      event.preventDefault();
      drag.current = {x:event.clientX, width:currentWidth(event)};
      event.currentTarget.setPointerCapture(event.pointerId);
    }}
    onPointerMove={event => {if (drag.current) resize(drag.current.width + event.clientX - drag.current.x,drag.current.width);}}
    onPointerUp={finish} onPointerCancel={finish} onLostPointerCapture={finish}
    onDoubleClick={onReset}
    onKeyDown={event => {
      const start=currentWidth(event);
      const value = event.key === 'ArrowLeft' ? start - 10 : event.key === 'ArrowRight' ? start + 10
        : event.key === 'Home' ? minimum : event.key === 'End' ? maximum : null;
      if (value === null) return;
      event.preventDefault();
      resize(value,start);
    }}/>
}

export function PointNameResizeHandle(props) {
  return <ColumnResizeHandle {...props} label="点名称" minimum={250} maximum={1440}/>;
}

// Default: give the spare width to the name. With an explicit width, leave spare space outside the table.
export function pointTableWidth(fixedWidth, nameWidth) {
  const minWidth=fixedWidth+(nameWidth??250);
  return {minWidth,width:nameWidth==null?undefined:minWidth};
}

export function usePointSequenceColumn(sourceOrder=false) {
  const [width,setWidth]=useState(null);
  const label=sourceOrder?'点表序号':'序号';
  const minimum=sourceOrder?76:52;
  const size=Math.max(minimum,width??(sourceOrder?80:64));
  return {
    width:size,
    col:<col style={{width:size}}/>,
    heading:<th scope="col" className="ps-point-resizable-heading">{label}
      <ColumnResizeHandle label={label} width={size} onResize={setWidth} minimum={minimum} maximum={180}/>
    </th>
  };
}
