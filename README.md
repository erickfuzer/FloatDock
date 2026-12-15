<div align="center">

# 🏝️ FloatDock

Transforma a barra de tarefas do **Windows 11** em uma dock flutuante: fundo transparente e uma ilha com blur no centro, com os apps, a bandeja e o relógio juntos. Sem janela e sem mais um ícone na bandeja.

![C++](https://img.shields.io/badge/C++20-00599C?style=for-the-badge&logo=cplusplus&logoColor=white)
![Win32](https://img.shields.io/badge/Win32-444444?style=for-the-badge)
![XAML](https://img.shields.io/badge/XAML-512BD4?style=for-the-badge)
![Windows](https://img.shields.io/badge/Windows_11-0078D4?style=for-the-badge)

<img src="docs/screenshot.png" alt="Dock flutuante na parte de baixo da tela, com os apps à esquerda, uma divisória e a bandeja com o relógio à direita, e as cores do fundo borradas atrás dela" width="760">
<br><br>

[![Como instalar](https://img.shields.io/badge/▶_Como_instalar-3F5F8F?style=for-the-badge)](#como-usar)

</div>

## Funcionalidades

- **Uma ilha só:** os apps, a bandeja e o relógio ficam juntos no centro, com uma divisória e um espaço livre para arrastar apps
- **Blur só onde precisa:** o resto da barra fica transparente, e a ilha escurece o fundo para os ícones e o relógio continuarem legíveis
- **Acompanha a barra:** a ilha cresce, diminui e se centraliza de novo quando um app abre ou fecha
- **Ocultar automaticamente:** continua sendo o do próprio Windows
- **Mostrar área de trabalho no lugar de sempre:** o botão fica invisível no canto inferior direito da tela, para não brigar com a memória muscular
- **Volta sozinha:** se o Explorer reiniciar, a dock é aplicada de novo em poucos segundos
- **Desliga na hora:** um comando devolve a barra original, sem reiniciar o Explorer
- **Aparência ajustável:** cor, contorno, cantos, folgas, divisória e blur ficam em um arquivo `.ini`
- **Leve de verdade:** um processo com cerca de 1,3 MB de memória privada e 0% de CPU parado

## Como funciona

A barra do Windows 11 é feita em XAML e roda dentro do `explorer.exe`. O FloatDock não altera nenhum arquivo do Windows: ele carrega uma DLL no Explorer e muda a barra na memória.

- **O vigia (`floatdock.exe`)** carrega a DLL com a `InitializeXamlDiagnosticsEx`, a API de diagnóstico de XAML do Windows, e depois fica parado esperando o aviso `TaskbarCreated`, que o Explorer envia quando reinicia.
- **A DLL (`floatdock_tap.dll`)** esconde o fundo da barra, desloca o grupo de apps e a bandeja para o centro e desenha a ilha atrás deles com um `HostBackdropBrush`. As posições só são recalculadas quando o layout da barra muda.
- **A transparência da janela** é redefinida pelo próprio `Taskbar.dll` de vez em quando. Por isso, a chamada dele a `SetWindowCompositionAttribute` é desviada na memória enquanto a dock está ligada.
- **A bandeja** ficava ao lado da lista de apps até o 25H2. No 26H2, ela passou a ser um item dentro da lista, e a DLL reconhece os dois casos.
- **Se a Microsoft mudar a barra,** os elementos que a DLL procura pelo nome podem não existir mais. Nesse caso, ela não mexe em nada e a barra fica como a original.

## Como usar

Os programas já compilados vêm no repositório, então não precisa de compilador nem de administrador. Feche antes o TranslucentTB ou outro programa que mude a barra.

**Sem instalar mais nada:** abra o PowerShell que já vem no Windows e rode:

```powershell
Invoke-WebRequest https://github.com/erickfuzer/FloatDock/archive/refs/heads/main.zip -OutFile "$env:TEMP\FloatDock.zip" -UseBasicParsing
Expand-Archive "$env:TEMP\FloatDock.zip" "$env:TEMP\FloatDock" -Force
powershell -ExecutionPolicy Bypass -File "$env:TEMP\FloatDock\FloatDock-main\install.ps1"
```

**Com o Git:**

```powershell
git clone https://github.com/erickfuzer/FloatDock.git
cd FloatDock
powershell -ExecutionPolicy Bypass -File .\install.ps1
```

O instalador copia tudo para `%LOCALAPPDATA%\Programs\FloatDock`, inicia a dock e a registra para abrir com o Windows, só para o seu usuário. Depois disso, os arquivos baixados podem ser apagados. Para atualizar, baixe a versão nova e instale do mesmo jeito: ela entra na hora e o seu `floatdock.ini` é mantido. Para remover, rode o `uninstall.ps1`, que vem junto no download.

> [!NOTE]
> Os programas não têm assinatura digital. O Windows pode mostrar um aviso, e o Controle Inteligente de Aplicativos, que pode vir ativo em uma instalação limpa, pode bloqueá-los.

### Comandos

| Comando | Ação |
|---|---|
| `floatdock.exe` | Ligar a dock |
| `floatdock.exe --off` | Voltar a barra original e encerrar |
| <kbd>Shift</kbd> pressionado ao iniciar | Não ligar a dock dessa vez |

### Aparência

Edite o `floatdock.ini` na pasta de instalação, rode `floatdock.exe --off` e abra o `floatdock.exe` de novo. As cores são em `AARRGGBB`, com a opacidade nos dois primeiros dígitos.

| Opção | Padrão | O que muda |
|---|---|---|
| `TintColor` | `99181818` | Tom sobre o blur. Mais opaco deixa os ícones mais legíveis em fundo claro |
| `BorderColor` | `26FFFFFF` | Contorno da ilha |
| `CornerRadius` | `14` | Arredondamento dos cantos |
| `MarginY` | `2` | Folga acima e abaixo da ilha |
| `PaddingX` | `14` | Espaço nas laterais da ilha |
| `Gap` | `48` | Espaço entre os apps e a bandeja |
| `DividerColor` | `59FFFFFF` | Divisória. `00FFFFFF` tira a linha |
| `Blur` | `1` | `0` deixa só o tom, sem blur |
| `MoveTray` | `1` | `0` mantém a bandeja no canto direito |

### Para desenvolver

Precisa do Visual Studio Build Tools, com C++ e o SDK do Windows:

```powershell
winget install --id Microsoft.VisualStudio.BuildTools --override "--passive --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

O resultado sai em `dist/`. O `floatdock.log`, na pasta de instalação, mostra o que aconteceu: `attached` sem `bar ready` quer dizer que a DLL carregou, mas não encontrou os elementos da barra. Sem `tray found`, ela não encontrou a bandeja.

## Limitações

- **Testado em um computador só:** Windows 11 26H2 (build 26300.10251), 64 bits, um monitor e escala de 100%. A versão anterior foi testada no 25H2 (build 26200.7840); o suporte a ele continua no código, mas não foi testado de novo. Vários monitores e outras escalas ainda não foram testados.
- **Atualizações do Windows:** uma mudança na barra pode fazer a dock parar de aparecer até o código ser ajustado.
- **Cliques fora da ilha:** com a barra visível, a faixa transparente ao lado da ilha ainda segura os cliques.
- **Programas que se penduram na barra:** os que criam uma janela própria ao lado da bandeja, como alguns medidores de bateria, continuam no canto direito.
- **Altura:** a barra do Windows tem 48 px, e a ilha não passa disso.

## Estrutura

```
FloatDock/
├── src/
│   ├── loader/loader.cpp   # vigia: carrega a DLL, reaplica se o Explorer reiniciar e desliga
│   └── tap/
│       ├── tap.cpp         # DLL que roda no Explorer: fundo, posições, ilha e transparência
│       └── tap.def         # funções exportadas
├── dist/                   # programas compilados, usados pelo instalador
├── docs/                   # print do README
├── floatdock.ini           # aparência padrão
├── build.ps1               # compila para dist/
├── install.ps1             # instala ou atualiza
├── uninstall.ps1           # remove
├── LICENSE
└── README.md
```

## Créditos

Não é afiliado à Microsoft. O [TranslucentTB](https://github.com/TranslucentTB/TranslucentTB) e o [Windhawk](https://windhawk.net) mostraram que dá para mudar a barra do Windows 11 por dentro do Explorer. Desenvolvido com o auxílio do [Claude](https://claude.ai) (Anthropic).

## Licença

[MIT](LICENSE): use, modifique e distribua à vontade.

<div align="center">
<sub>Feito por <a href="https://github.com/erickfuzer">Erick Fuzer</a></sub>
</div>
