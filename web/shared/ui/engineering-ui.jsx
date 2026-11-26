import React, {useEffect, useId, useRef} from 'react';
import {Tooltip} from './Tooltip.jsx';
import devicesIcon from './icons/devices.svg';
import pointsIcon from './icons/points.svg';
import forwardIcon from './icons/forward.svg';
import plusIcon from './icons/plus.svg';
import searchIcon from './icons/search.svg';
import chevronIcon from './icons/chevron.svg';
import downIcon from './icons/down.svg';
import gearIcon from './icons/gear.svg';
import infoIcon from './icons/info.svg';
import arrowIcon from './icons/arrow.svg';
import backIcon from './icons/back.svg';
import copyIcon from './icons/copy.svg';
import trashIcon from './icons/trash.svg';
import closeIcon from './icons/close.svg';
import refreshIcon from './icons/refresh.svg';
import checkIcon from './icons/check.svg';
export const engineeringIcons = {devices: devicesIcon, points: pointsIcon, forward: forwardIcon, plus: plusIcon, search: searchIcon, chevron: chevronIcon, down: downIcon, gear: gearIcon, info: infoIcon, arrow: arrowIcon, back: backIcon, copy: copyIcon, trash: trashIcon, close: closeIcon, check: checkIcon, refresh: refreshIcon};
export function Icon({name, size = 18}) {
  return <img className={`eg-icon eg-icon-${name}`} src={engineeringIcons[name]} width={size} height={size} alt="" aria-hidden="true"/>;
}
export function Badge({children, tone = 'neutral'}) {return <span className={`eg-badge eg-badge-${tone}`}>{children}</span>;}
export function Field({label, children, hint, error, className = '', standard = false}) {
  const id=useId(),errorId=useId();
  if(standard){
    const input=React.Children.only(children),controlId=input.props.id||id;
    const control=React.cloneElement(input,{id:controlId,'aria-invalid':error?true:input.props['aria-invalid'],'aria-describedby':[input.props['aria-describedby'],error?errorId:null].filter(Boolean).join(' ')||undefined});
    return <div className={`pc-field ${className}`}><label htmlFor={controlId}>{label}</label><Tooltip content={hint} placement={error?'top':'bottom'}>{control}</Tooltip>{error&&<small id={errorId} className="eg-inline-error">{error}</small>}</div>;
  }
  return <label className={`${standard ? 'pc-field' : 'eg-field'} ${className}`}><span>{label}</span>{children}{hint && <small>{hint}</small>}{error && <small className="eg-inline-error">{error}</small>}</label>;
}
export function EmptyState({title, children}) {return <div className="eg-empty"><strong>{title}</strong>{children && <p>{children}</p>}</div>;}
export function Dialog({title, titleAside, onClose, children, footer, wide = false, busy = false, drawer = false, showClose = true, className = ''}) {
  const ref = useRef(null);
  const titleId = useId();
  useEffect(() => {
    const dialog = ref.current;
    dialog.showModal();
    dialog.querySelector('input:not([readonly]):not([disabled]):not([type="hidden"]), select:not([disabled]), textarea:not([disabled])')?.focus();
    return () => {if (dialog.open) dialog.close();};
  }, []);
  return <dialog ref={ref} className={`eg-dialog ${wide ? 'eg-dialog-wide' : ''} ${drawer ? 'eg-dialog-drawer' : ''} ${className}`} aria-labelledby={titleId} onCancel={event => {event.preventDefault(); if (!busy) onClose();}}>
    <div className="eg-dialog-header"><h2 id={titleId}>{title}</h2>{titleAside}{showClose&&<button className="eg-icon-button" type="button" aria-label="关闭" disabled={busy} onClick={onClose}><Icon name="close"/></button>}</div>
    <div className="eg-dialog-body">{children}</div>{footer && <div className="eg-dialog-footer">{footer}</div>}
  </dialog>;
}
