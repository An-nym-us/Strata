// Dragging, for every view that moves things: what is picked up follows the pointer as a raised
// copy, the view is told where it is, edges scroll, Escape puts it back. With a finger it starts
// after a short hold, so that a swipe still scrolls.
import { reducedMotion } from './motion.js'

const FAR = 5 // how many pixels the pointer goes before a press is a drag and no longer a click
const HOLD = 260 // how long a finger rests before it picks something up, in milliseconds
const EDGE = 48 // how near an edge the pointer scrolls it

// Called from pointerdown. `take`: the element picked up; without it nothing follows the pointer and the
// view draws the move itself. `start`, `move(x, y)`, `drop`, `cancel`
// are the view's; `scrollers` gives the elements whose edges scroll. `settle` gives the element the
// copy flies to when it is let go. The click that ends a drag is swallowed.
export function dragFrom(event, { take = null, start = () => {}, move, drop, cancel = () => {}, scrollers = () => [], settle = () => null }) {
  if (event.button !== 0) {
    return
  }
  const touch = event.pointerType === 'touch'
  const from = { x: event.clientX, y: event.clientY }
  let at = from
  let copy = null
  let on = false
  let frame = 0
  let timer = touch ? setTimeout(() => begin(), HOLD) : 0

  const place = () => copy && (copy.style.transform = `translate(${at.x - from.x}px, ${at.y - from.y}px) rotate(1.6deg) scale(1.02)`)
  function begin() {
    on = true
    if (take) {
      const box = take.getBoundingClientRect()
      copy = take.cloneNode(true)
      copy.classList.add('drag-copy')
      Object.assign(copy.style, { left: `${box.left}px`, top: `${box.top}px`, width: `${box.width}px`, height: `${box.height}px` })
      document.body.appendChild(copy)
    }
    document.documentElement.classList.add('dragging')
    start()
    place()
    const tick = () => {
      for (const element of scrollers(at.x, at.y)) {
        const edges = element.getBoundingClientRect()
        const push = (near, far) => (near < EDGE ? -(EDGE - near) : far < EDGE ? EDGE - far : 0) / 4
        element.scrollLeft += push(at.x - edges.left, edges.right - at.x)
        element.scrollTop += push(at.y - edges.top, edges.bottom - at.y)
      }
      frame = requestAnimationFrame(tick)
    }
    tick()
  }
  const moved = (next) => {
    at = { x: next.clientX, y: next.clientY }
    if (!on) {
      const far = Math.hypot(at.x - from.x, at.y - from.y) > FAR
      if (touch && far) {
        end() // a swipe: the page scrolls
      } else if (far) {
        begin()
      }
    }
    if (on) {
      next.preventDefault()
      place()
      move(at.x, at.y)
    }
  }
  const letGo = () => {
    const dragged = copy
    const was = on
    end()
    if (!was) {
      return
    }
    window.addEventListener('click', swallow, { capture: true, once: true })
    setTimeout(() => window.removeEventListener('click', swallow, { capture: true }), 0)
    drop(at.x, at.y)
    land(dragged)
  }
  // The copy flies to where the thing now stands, and is gone.
  const land = (dragged) => {
    if (!dragged) {
      return
    }
    const target = settle()
    if (!target || reducedMotion()) {
      dragged.remove()
      return
    }
    requestAnimationFrame(() => {
      const box = target.getBoundingClientRect()
      dragged.classList.add('landing')
      dragged.style.transform = `translate(${box.left - parseFloat(dragged.style.left)}px, ${box.top - parseFloat(dragged.style.top)}px)`
      setTimeout(() => dragged.remove(), 180)
    })
  }
  const swallow = (click) => {
    click.stopPropagation()
    click.preventDefault()
  }
  const key = (press) => {
    if (press.key === 'Escape') {
      stopped()
    }
  }
  const stopped = () => {
    const dragged = copy
    const was = on
    end()
    if (was) {
      cancel()
      land(dragged)
    }
  }
  const still = (touchMove) => on && touchMove.preventDefault() // the page does not scroll under a drag
  function end() {
    clearTimeout(timer)
    timer = 0
    cancelAnimationFrame(frame)
    copy = null
    on = false
    document.documentElement.classList.remove('dragging')
    window.removeEventListener('pointermove', moved)
    window.removeEventListener('pointerup', letGo)
    window.removeEventListener('pointercancel', stopped)
    window.removeEventListener('keydown', key)
    window.removeEventListener('touchmove', still)
  }
  window.addEventListener('pointermove', moved, { passive: false })
  window.addEventListener('pointerup', letGo)
  window.addEventListener('pointercancel', stopped)
  window.addEventListener('keydown', key)
  window.addEventListener('touchmove', still, { passive: false })
}
