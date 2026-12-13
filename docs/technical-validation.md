# Technical Validation

## Model
Meta SeamlessStreaming (2.5B)

Source:
https://huggingface.co/facebook/seamless-streaming

## Officially Supported Capabilities

- Streaming ASR: 96 languages
- Simultaneous speech input: 101 languages
- Simultaneous text output: 96 languages
- Simultaneous speech output: 36 languages

## Language Support

Vietnamese is listed in the model card's
Text-to-Speech language section.

Initial language pairs:
- English -> Vietnamese
- Vietnamese -> English

## Validation Status

| Test | Status |
|---|---|
| Vietnamese TTS listed | Confirmed in model card |
| English -> Vietnamese audio | Pending |
| Vietnamese -> English audio | Pending |
| Streaming behavior | Pending |
| End-to-end latency | Pending |
| 10-minute stability | Pending |

## Technical Constraints

- 2.5B parameters
- GPU inference recommended
- CPU inference is not recommended
- Model license: CC-BY-NC-4.0

## Next Steps

1. Set up inference environment.
2. Test English -> Vietnamese.
3. Test Vietnamese -> English.
4. Measure streaming latency.
5. Benchmark hardware requirements.