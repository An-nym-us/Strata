// The fewest characters a new password has: what the server's settings say once somebody is logged in, and before that
// only the least any company may ask for. The server is the judge: it refuses a shorter one, saying its own number.
import { session } from '../server/api.js'

// Below this no company may go (src/login/Passwords.cpp, MinPassword).
export const FEWEST_EVER = 8

// The fewest the logged-in person's server asks for.
export function leastPasswordLength() {
  return (session.user && session.user.settings && session.user.settings.password_minlength) || FEWEST_EVER
}
