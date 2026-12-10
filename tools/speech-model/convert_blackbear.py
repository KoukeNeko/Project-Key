"""BlackBear-ASR (OpenFormosa, Apache-2.0) -> the two files of the speech model (core/engine/SpeechModel.h).

    python convert_blackbear.py <release folder> <blackbear-asr checkout> <llama.cpp checkout> <out folder>

<release folder> is a download of huggingface.co/OpenFormosa/blackbear-asr; the checkout of github.com/OpenFormosa/blackbear-asr
runs its instruction conditioner once per task here, so the engine never needs it. Writes:
  speech.gguf          Barbet, the language model, with its tokenizer (general.architecture "llama" only so that llama.cpp
                       can load the tokenizer alone; the tensors are read by core/engine/BlackBear.cpp)
  speech-encoder.gguf  the acoustic encoder, the bridge into Barbet, and per task what the instruction adds to every block
"""
import argparse, json, sys
from pathlib import Path
import numpy as np

p = argparse.ArgumentParser()
p.add_argument('release'); p.add_argument('upstream'); p.add_argument('llama'); p.add_argument('out')
p.add_argument('--lm-type', default='q8_0', choices=['f32', 'f16', 'q8_0'])
p.add_argument('--encoder-type', default='f16', choices=['f32', 'f16', 'q8_0'])
a = p.parse_args()
sys.path.insert(0, str(Path(a.llama) / 'gguf-py')); sys.path.insert(0, str(Path(a.upstream) / 'src'))
import gguf, torch
from torch.nn import functional as F
from blackbear_ice.api import BlackBearASR, TRANSCRIBE, LANGUAGE_TASK, HOTWORDS, NO_SPEECH, HOTWORD_LIST_MAX
from blackbear_ice.training.text import TASKS

TYPES = {'f32': gguf.GGMLQuantizationType.F32, 'f16': gguf.GGMLQuantizationType.F16, 'q8_0': gguf.GGMLQuantizationType.Q8_0}
# Dictation offers these languages (Mandarin, Taiwanese, either); their encoder tasks and instructions.
LANGUAGES = ['zh', 'nan', 'auto']

asr = BlackBearASR.from_pretrained(a.release, device='cpu')
core = asr.core; enc = core.encoder; cfg = enc.config; bridge = core.bridge; lm = core.ice.barbet; tok = core.ice.tokenizer
lc = lm.config
out = Path(a.out); out.mkdir(parents=True, exist_ok=True)


def f32(t): return t.detach().float().cpu().numpy()


def add(w, name, array, kind=None):
    """kind: the type for a matrix (rows of whole Q8_0 blocks only); vectors and odd shapes stay float32"""
    array = np.ascontiguousarray(array, dtype=np.float32)
    t = TYPES[kind] if kind and array.ndim == 2 else TYPES['f32']
    if t == TYPES['q8_0'] and array.shape[-1] % 32: t = TYPES['f16']
    if t == TYPES['f32']: w.add_tensor(name, array)
    elif t == TYPES['f16']: w.add_tensor(name, array.astype(np.float16))
    else: w.add_tensor(name, gguf.quants.quantize(array, t), raw_dtype=t)


# ---------------------------------------------------------------- speech-encoder.gguf
w = gguf.GGUFWriter(str(out / 'speech-encoder.gguf'), 'blackbear-encoder')
w.add_name('BlackBear-ASR acoustic encoder'); w.add_license('Apache-2.0')
for key, value in [('sample_rate', cfg.sample_rate), ('n_mels', cfg.n_mels), ('win_length', cfg.win_length), ('hop_length', cfg.hop_length),
                   ('chunk_ms', cfg.chunk_ms), ('model_dim', cfg.model_dim), ('heads', cfg.attention_heads), ('conditioner_dim', cfg.conditioner_dim),
                   ('lm_dim', lc.hidden_size)]:
    w.add_uint32(f'blackbear.{key}', int(value))
w.add_array('blackbear.blocks_per_stage', [int(n) for n in cfg.blocks_per_stage])
w.add_array('blackbear.left_windows_ms', [int(n) for n in cfg.left_windows_ms])
w.add_float32('blackbear.bridge_scale', float(bridge.scale))
add(w, 'frontend.window', f32(enc.frontend.window))
add(w, 'frontend.mel', f32(enc.frontend.mel_filters).T)          # [bins, mels] -> ggml [bins, mels]
add(w, 'input_conv.w', f32(enc.input_conv.conv.weight)); add(w, 'input_conv.b', f32(enc.input_conv.conv.bias))
for i, c in enumerate(enc.down): add(w, f'down.{i}.w', f32(c.conv.weight)); add(w, f'down.{i}.b', f32(c.conv.bias))
kind = a.encoder_type
for s, stage in enumerate(enc.stages):
    for j, b in enumerate(stage):
        pre = f'stage.{s}.{j}.'
        for n, norm in enumerate(b.norms): add(w, f'{pre}norm{n}.w', f32(norm.weight)); add(w, f'{pre}norm{n}.b', f32(norm.bias))
        for name, lin in [('ff1a', b.ff1[0]), ('ff1b', b.ff1[3]), ('ff2a', b.ff2[0]), ('ff2b', b.ff2[3]), ('qkv', b.qkv), ('out', b.out),
                          ('read_query', b.read_query), ('gamma', b.gamma), ('beta', b.beta), ('gate', b.gate), ('point_in', b.point_in),
                          ('point_out', b.point_out)]:
            add(w, f'{pre}{name}.w', f32(lin.weight), kind if lin.weight.shape[0] > 1 else None); add(w, f'{pre}{name}.b', f32(lin.bias))
        add(w, f'{pre}depthwise.w', f32(b.depthwise.conv.weight)[:, 0, :]); add(w, f'{pre}depthwise.b', f32(b.depthwise.conv.bias))
        add(w, f'{pre}slope', f32(-F.softplus(b.relative_slope.float())))
lin = bridge.layers
add(w, 'bridge.norm.w', f32(lin[0].weight)); add(w, 'bridge.norm.b', f32(lin[0].bias))
add(w, 'bridge.fc1.w', f32(lin[1].weight), kind); add(w, 'bridge.fc1.b', f32(lin[1].bias))
add(w, 'bridge.fc2.w', f32(lin[3].weight), kind); add(w, 'bridge.fc2.b', f32(lin[3].bias))
# The instruction reaches the encoder only through read_key / read_value of its routed tokens, which depend on the task alone.
w.add_array('blackbear.tasks', LANGUAGES)
with torch.no_grad():
    for language in LANGUAGES:
        task = LANGUAGE_TASK[language]; text, controls = TASKS[task]
        tokens = core.conditioner(text or '', controls).acoustic_tokens[0]
        for s, stage in enumerate(enc.stages):
            for j, b in enumerate(stage):
                add(w, f'ins.{language}.{s}.{j}.k', f32(b.read_key(tokens)))          # [T, c] -> ggml [c, T]
                add(w, f'ins.{language}.{s}.{j}.v', f32(b.read_value(tokens)).T)      # [c, T] -> ggml [T, c]
w.write_header_to_file(); w.write_kv_data_to_file(); w.write_tensors_to_file(); w.close()

# ---------------------------------------------------------------- speech.gguf
w = gguf.GGUFWriter(str(out / 'speech.gguf'), 'llama')
w.add_name('BlackBear-ASR language model (Barbet 1B)'); w.add_license('Apache-2.0')
types = [lc.layer_type(i) for i in range(lc.num_hidden_layers)]
if 'sliding_attention' in types or lc.attention_sink or lc.qk_logit_clip or lc.rope_scaling or not lc.qk_norm:
    raise SystemExit('this Barbet uses features SpeechModel.cpp does not implement')
mixer0 = lm.model.layers[types.index('mamba')].mixer
for key, value in [('n_layer', lc.num_hidden_layers), ('n_embd', lc.hidden_size), ('n_head', lc.num_attention_heads),
                   ('n_head_kv', lc.num_key_value_heads), ('head_dim', lc.head_dim), ('n_vocab', len(tok)), ('eos', tok.eos_token_id),
                   ('ssm_inner', mixer0.inner_size), ('ssm_heads', mixer0.num_heads), ('ssm_groups', mixer0.num_groups),
                   ('ssm_state', mixer0.d_state), ('ssm_conv', mixer0.d_conv), ('hotwords_max', HOTWORD_LIST_MAX)]:
    w.add_uint32(f'blackbear.lm.{key}', int(value))
w.add_float32('blackbear.lm.rope_theta', float(lc.rope_theta)); w.add_float32('blackbear.lm.rms_eps', float(lc.rms_norm_eps))
w.add_float32('blackbear.lm.ssm_norm_eps', float(mixer0.norm.eps))
w.add_array('blackbear.lm.mamba', [int(t == 'mamba') for t in types])
w.add_array('blackbear.lm.tasks', LANGUAGES)
w.add_array('blackbear.lm.instructions', [TRANSCRIBE[LANGUAGE_TASK[l]] for l in LANGUAGES])
w.add_string('blackbear.lm.prefix', '<|user_channel|>'); w.add_string('blackbear.lm.middle', '\n\n[audio]\n')
w.add_string('blackbear.lm.suffix', '\n[/audio]\n<|assistant_channel|>')
w.add_string('blackbear.lm.hotwords', HOTWORDS); w.add_string('blackbear.lm.no_speech', NO_SPEECH)
# Tokenizer (GPT-2 byte-level BPE), as llama.cpp reads it.
tj = json.loads((Path(a.release) / 'barbet' / 'tokenizer.json').read_text(encoding='utf-8'))
size = max(max(tj['model']['vocab'].values()), max(t['id'] for t in tj['added_tokens'])) + 1
tokens = [f'[PAD{i}]' for i in range(size)]; kinds = [gguf.TokenType.UNUSED] * size
for piece, i in tj['model']['vocab'].items(): tokens[i] = piece; kinds[i] = gguf.TokenType.NORMAL
for t in tj['added_tokens']:
    tokens[t['id']] = t['content']; kinds[t['id']] = gguf.TokenType.CONTROL if t['special'] else gguf.TokenType.USER_DEFINED
merges = [m if isinstance(m, str) else ' '.join(m) for m in tj['model']['merges']]
w.add_tokenizer_model('gpt2'); w.add_tokenizer_pre('gpt-2')
w.add_token_list(tokens); w.add_token_types(kinds); w.add_token_merges(merges)
w.add_bos_token_id(tok.bos_token_id); w.add_eos_token_id(tok.eos_token_id); w.add_pad_token_id(tok.pad_token_id)
w.add_add_bos_token(False); w.add_add_eos_token(False)
kind = a.lm_type
m = lm.model
add(w, 'token_embd', f32(m.embed_tokens.weight), kind); add(w, 'output_norm', f32(m.norm.weight))
for i, layer in enumerate(m.layers):
    pre = f'blk.{i}.'; x = layer.mixer
    add(w, pre + 'attn_norm', f32(layer.input_layernorm.weight)); add(w, pre + 'ffn_norm', f32(layer.post_attention_layernorm.weight))
    add(w, pre + 'ffn_gate', f32(layer.mlp.gate_proj.weight), kind); add(w, pre + 'ffn_up', f32(layer.mlp.up_proj.weight), kind)
    add(w, pre + 'ffn_down', f32(layer.mlp.down_proj.weight), kind)
    if types[i] == 'mamba':
        add(w, pre + 'ssm_in', np.concatenate([f32(x.in_proj_z.weight), f32(x.in_proj_x.weight), f32(x.in_proj_b.weight),
                                                f32(x.in_proj_c.weight), f32(x.in_proj_dt.weight)]), kind)
        add(w, pre + 'ssm_conv1d', np.concatenate([f32(x.conv_x.weight), f32(x.conv_b.weight), f32(x.conv_c.weight)])[:, 0, :])
        add(w, pre + 'ssm_conv1d_b', np.concatenate([f32(x.conv_x.bias), f32(x.conv_b.bias), f32(x.conv_c.bias)]))
        add(w, pre + 'ssm_dt_b', f32(x.dt_bias))
        add(w, pre + 'ssm_a', -np.exp(f32(x.A_log.float()))[:, None])        # ggml [1, heads]
        add(w, pre + 'ssm_d', f32(x.D)[:, None])
        add(w, pre + 'ssm_norm', f32(x.norm.weight).reshape(x.num_groups, x.group_size))
        add(w, pre + 'ssm_out', f32(x.out_proj.weight), kind)
    else:
        for n in ('q', 'k', 'v', 'o'): add(w, pre + f'attn_{n}', f32(getattr(x, f'{n}_proj').weight), kind)
        add(w, pre + 'attn_q_norm', f32(x.q_norm.weight)); add(w, pre + 'attn_k_norm', f32(x.k_norm.weight))
w.write_header_to_file(); w.write_kv_data_to_file(); w.write_tensors_to_file(); w.close()
print('wrote', out / 'speech.gguf', out / 'speech-encoder.gguf')
