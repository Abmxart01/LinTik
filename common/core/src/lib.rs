//! LinTik core. Holds no TikTok credentials and opens no TikTok connection:
//! the host feeds it chat poll snapshots and executes the actions it returns.
pub mod player;
pub mod css;
pub mod donate;
pub mod listen;
pub mod ffi;
pub mod model;
pub mod music;
pub mod rules;
pub mod server;
pub mod state;
