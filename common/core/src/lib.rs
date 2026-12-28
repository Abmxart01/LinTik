//! LinTik core. Holds no TikTok credentials and opens no TikTok connection:
//! the host feeds it chat poll snapshots and executes the actions it returns.
pub mod aeri;
pub mod css;
pub mod donate;
pub mod ffi;
pub mod listen;
pub mod model;
pub mod music;
mod player;
pub mod rules;
pub mod server;
pub mod state;
