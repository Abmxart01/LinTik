/// Minimal zero-dependency Protocol Buffers wire-format reader and writer
/// tailored for TikTok Live Webcast binary frames.

#[derive(Debug, Clone, Copy)]
pub enum WireField<'a> {
    Varint(u64),
    Bytes(&'a [u8]),
    Fixed64(u64),
    Fixed32(u32),
}

pub struct ProtoReader<'a> {
    buf: &'a [u8],
    pos: usize,
}

impl<'a> ProtoReader<'a> {
    pub fn new(buf: &'a [u8]) -> Self {
        Self { buf, pos: 0 }
    }

    pub fn next_field(&mut self) -> Option<(u32, WireField<'a>)> {
        if self.pos >= self.buf.len() {
            return None;
        }
        let key = self.read_varint()?;
        let field_num = (key >> 3) as u32;
        let wire_type = (key & 0x07) as u8;
        if field_num == 0 {
            return None;
        }

        let value = match wire_type {
            0 => WireField::Varint(self.read_varint()?),
            1 => {
                if self.pos + 8 > self.buf.len() {
                    return None;
                }
                let mut arr = [0u8; 8];
                arr.copy_from_slice(&self.buf[self.pos..self.pos + 8]);
                self.pos += 8;
                WireField::Fixed64(u64::from_le_bytes(arr))
            }
            2 => {
                let len = self.read_varint()? as usize;
                if self.pos.checked_add(len).map_or(true, |end| end > self.buf.len()) {
                    return None;
                }
                let slice = &self.buf[self.pos..self.pos + len];
                self.pos += len;
                WireField::Bytes(slice)
            }
            5 => {
                if self.pos + 4 > self.buf.len() {
                    return None;
                }
                let mut arr = [0u8; 4];
                arr.copy_from_slice(&self.buf[self.pos..self.pos + 4]);
                self.pos += 4;
                WireField::Fixed32(u32::from_le_bytes(arr))
            }
            _ => return None,
        };
        Some((field_num, value))
    }

    fn read_varint(&mut self) -> Option<u64> {
        let mut result: u64 = 0;
        let mut shift: u32 = 0;
        while self.pos < self.buf.len() && shift < 64 {
            let byte = self.buf[self.pos];
            self.pos += 1;
            result |= ((byte & 0x7F) as u64) << shift;
            if (byte & 0x80) == 0 {
                return Some(result);
            }
            shift += 7;
        }
        None
    }
}

pub fn bytes_to_string(bytes: &[u8]) -> String {
    String::from_utf8_lossy(bytes).into_owned()
}

#[derive(Default)]
pub struct ProtoWriter {
    buf: Vec<u8>,
}

impl ProtoWriter {
    pub fn new() -> Self {
        Self { buf: Vec::new() }
    }

    pub fn into_bytes(self) -> Vec<u8> {
        self.buf
    }

    fn write_varint_raw(&mut self, mut val: u64) {
        loop {
            let mut byte = (val & 0x7F) as u8;
            val >>= 7;
            if val != 0 {
                byte |= 0x80;
            }
            self.buf.push(byte);
            if val == 0 {
                break;
            }
        }
    }

    fn write_tag(&mut self, field_num: u32, wire_type: u8) {
        self.write_varint_raw(((field_num as u64) << 3) | (wire_type as u64));
    }

    pub fn write_uint64(&mut self, field_num: u32, val: u64) {
        if val != 0 {
            self.write_tag(field_num, 0);
            self.write_varint_raw(val);
        }
    }

    pub fn write_int64(&mut self, field_num: u32, val: i64) {
        if val != 0 {
            self.write_tag(field_num, 0);
            self.write_varint_raw(val as u64);
        }
    }

    pub fn write_string(&mut self, field_num: u32, val: &str) {
        if !val.is_empty() {
            self.write_bytes(field_num, val.as_bytes());
        }
    }

    pub fn write_bytes(&mut self, field_num: u32, val: &[u8]) {
        if !val.is_empty() {
            self.write_tag(field_num, 2);
            self.write_varint_raw(val.len() as u64);
            self.buf.extend_from_slice(val);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn roundtrips_varint_string_and_bytes_fields() {
        let mut w = ProtoWriter::new();
        w.write_uint64(1, 7456123456789012345);
        w.write_string(7, "im_enter_room");
        w.write_bytes(8, &[0x01, 0x02, 0x03]);
        let raw = w.into_bytes();

        let mut r = ProtoReader::new(&raw);
        let mut seen = Vec::new();
        while let Some((num, field)) = r.next_field() {
            seen.push((num, field));
        }
        assert_eq!(seen.len(), 3);
        assert_eq!(seen[0].0, 1);
        match seen[0].1 {
            WireField::Varint(v) => assert_eq!(v, 7456123456789012345),
            _ => panic!("expected varint"),
        }
        assert_eq!(seen[1].0, 7);
        match seen[1].1 {
            WireField::Bytes(b) => assert_eq!(bytes_to_string(b), "im_enter_room"),
            _ => panic!("expected string bytes"),
        }
        assert_eq!(seen[2].0, 8);
        match seen[2].1 {
            WireField::Bytes(b) => assert_eq!(b, &[0x01, 0x02, 0x03]),
            _ => panic!("expected raw bytes"),
        }
    }
}
